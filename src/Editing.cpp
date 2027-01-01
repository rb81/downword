#include "Editing.h"

#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Model.h"
#include "markdown/Parser.h"
#include "markdown/Navigation.h"
#include "markdown/Properties.h"
#include "markdown/Serializer.h"

#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include <QGuiApplication>
#include <QInputDialog>
#include <QMimeData>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTextEdit>
#include <QTextCursor>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextLine>
#include <QTextTable>
#include <QFont>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <optional>
#include <functional>

// Property IDs and kind/group/marker values — derived from the shared
// definitions so the editing layer cannot drift from the renderer.
namespace {

// macOS selectionIsInHeaderRow: true when any part of the cursor's range
// (or the caret itself) lies in a table's header row. Tables are always
// children of the root frame in this port (quotes and lists are block
// formats, not frames, and nested tables cannot be produced).
bool rangeInTableHeader(const QTextCursor &cursor);

bool rangeInTableHeader(const QTextCursor &cursor)
{
    const QTextDocument *doc = cursor.document();
    if (!doc)
        return false;
    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();
    for (QTextFrame *f : doc->rootFrame()->childFrames()) {
        QTextTable *t = qobject_cast<QTextTable *>(f);
        if (!t)
            continue;
        for (int c = 0; c < t->columns(); ++c) {
            const QTextTableCell cell = t->cellAt(0, c);
            const int cs = cell.firstCursorPosition().position();
            const int ce = cell.lastCursorPosition().position();
            const bool hit = start == end ? (cs <= start && start <= ce)
                                          : (cs < end && ce > start);
            if (hit)
                return true;
        }
    }
    return false;
}

constexpr int PropBlockKind = md::BlockKind;
constexpr int PropBlockLevel = md::BlockLevel;
constexpr int PropBlockSetext = md::BlockSetext;
constexpr int PropBlockFence = md::BlockFence;
constexpr int PropBlockInfo = md::BlockInfo;
constexpr int PropBlockPath = md::BlockPath;
constexpr int PropBlockRawId = md::BlockRawId;
constexpr int PropBlockGroupId = md::BlockGroupId;
constexpr int PropBlockGroupKind = md::BlockGroupKind;
constexpr int PropBlockMarkerKind = md::BlockMarkerKind;
constexpr int PropInlineTokens = md::InlineTokens;
constexpr int PropInlinePrefix = md::InlinePrefix;
constexpr int PropBlockRawText = md::BlockRawText;
constexpr int PropBlockAlign = md::BlockAlign;

// Block::Kind values from Model.h
constexpr int KindParagraph = int(md::Block::Paragraph);
constexpr int KindHeading = int(md::Block::Heading);
constexpr int KindCodeBlock = int(md::Block::CodeBlock);
constexpr int KindQuote = int(md::Block::Quote);
constexpr int KindDivider = int(md::Block::Divider);
constexpr int KindFrontmatter = int(md::Block::Frontmatter);
constexpr int KindHtml = int(md::Block::Html);

// GroupKind values
constexpr int GroupNone = md::GroupNone;
constexpr int GroupListTight = md::GroupListTight;
constexpr int GroupListLoose = md::GroupListLoose;
constexpr int GroupQuote = md::GroupQuote;

// MarkerKind values
constexpr int MarkerNone = md::MarkerNone;
constexpr int MarkerBullet = md::MarkerBullet;
constexpr int MarkerNumbered = md::MarkerNumbered;
constexpr int MarkerTask = md::MarkerTask;
}

namespace Editing {

namespace {

// Defined with the table editing helpers below; re-asserts position bold
// after inline toggles (applyVisualFromTokens resets the weight, which
// would otherwise visually unbold header cells on an italic toggle).
void fixupHeaderBold(QTextTable *table);

// Re-asserts header bold on every table intersecting [start, end).
void fixupTableBoldInRange(QTextDocument *doc, int start, int end)
{
    for (QTextFrame *f : doc->rootFrame()->childFrames()) {
        QTextTable *t = qobject_cast<QTextTable *>(f);
        if (!t)
            continue;
        if (t->firstPosition() - 1 <= end && t->lastPosition() + 1 >= start)
            fixupHeaderBold(t);
    }
}

} // namespace

namespace Token {
const QString strong = QStringLiteral("strong:*");
const QString emphasis = QStringLiteral("em:*");
const QString strike = QStringLiteral("strike");
const QString code = QStringLiteral("code");
const QString underline = QStringLiteral("underline");
const QString highlight = QStringLiteral("highlight");
} // namespace Token

void clearHighlight(QTextCharFormat &format, const QTextDocument *document)
{
    QStringList tokens = format.property(PropInlineTokens).toStringList();
    if (!tokens.removeAll(Token::highlight))
        return;
    format.setProperty(PropInlineTokens, tokens);
    if (tokens.contains(Token::code))
        format.setBackground(md::RenderStyle::of(document).codeBackground);
    else
        format.clearBackground();
}

// Recompute the visual char format from the token list, matching the
// logic in DocumentRenderer.cpp's visualFormat(). Only token-driven
// properties are modified; base formatting (font size, family) is preserved.
static void applyVisualFromTokens(QTextCharFormat &fmt, const QStringList &tokens,
                                   const QFont &bodyFont, const QFont &monoFont,
                                   const QColor &codeBg, const QColor &linkColor,
                                   const QColor &highlightBg)
{
    // Reset only token-driven properties. Preserve font size/family from base.
    const qreal pointSize = fmt.fontPointSize();
    const QString fontFamily = fmt.fontFamilies().toStringList().value(0);

    fmt.setFontWeight(QFont::Normal);
    fmt.setFontItalic(false);
    fmt.setFontStrikeOut(false);
    fmt.setBackground(Qt::transparent);
    fmt.setAnchor(false);
    fmt.setAnchorHref(QString());
    fmt.setFontUnderline(false);
    fmt.setForeground(QColor());

    // Restore base font if it was changed by a previous token application.
    if (!fontFamily.isEmpty() && fontFamily != monoFont.family())
        fmt.setFontFamilies({fontFamily});
    if (pointSize > 0)
        fmt.setFontPointSize(pointSize);

    for (const QString &tok : tokens) {
        if (tok.startsWith(QLatin1String("strong:"))) {
            md::setBold(fmt, true);
        } else if (tok.startsWith(QLatin1String("em:"))) {
            fmt.setFontItalic(true);
        } else if (tok == QLatin1String("strike")) {
            fmt.setFontStrikeOut(true);
        } else if (tok == QLatin1String("underline")) {
            fmt.setFontUnderline(true);
        } else if (tok == QLatin1String("highlight")) {
            fmt.setBackground(highlightBg);
        } else if (tok == QLatin1String("code")) {
            fmt.setFontFamilies({monoFont.family()});
            fmt.setBackground(codeBg);
        } else if (tok.startsWith(QLatin1String("link:")) || tok.startsWith(QLatin1String("auto:"))) {
            const QString url = tok.mid(5).split(QChar(0x1f)).value(0);
            fmt.setAnchor(true);
            fmt.setAnchorHref(url);
            fmt.setFontUnderline(true);
            fmt.setForeground(linkColor);
        }
    }
}

// Walk every char fragment overlapping [start, end) and apply `fn` to its format.
static void forEachFragment(QTextDocument *doc, int start, int end,
                             const std::function<void(QTextCharFormat &)> &fn)
{
    QTextBlock block = doc->findBlock(start);
    while (block.isValid() && block.position() < end) {
        const int blockEnd = block.position() + block.length();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || frag.text().isEmpty())
                continue;
            const int fragStart = frag.position();
            const int fragEnd = fragStart + frag.length();
            const int overlapStart = qMax(fragStart, start);
            const int overlapEnd = qMin(fragEnd, end);
            if (overlapStart >= overlapEnd)
                continue;
            // Avoid the block separator position.
            if (overlapStart >= blockEnd - 1 && fragStart >= blockEnd - 1)
                continue;

            QTextCharFormat fmt = frag.charFormat();
            fn(fmt);

            QTextCursor c(doc);
            c.setPosition(overlapStart);
            c.setPosition(overlapEnd, QTextCursor::KeepAnchor);
            c.setCharFormat(fmt);
        }
        block = block.next();
    }
}

bool hasInlineToken(const QTextCursor &cursor, const QString &token)
{
    if (!cursor.hasSelection())
        return cursor.charFormat().property(PropInlineTokens).toStringList().contains(token);

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();
    bool allHave = true;
    bool anyFound = false;

    QTextDocument *doc = cursor.document();
    QTextBlock block = doc->findBlock(start);
    while (block.isValid() && block.position() < end) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || frag.text().isEmpty())
                continue;
            const int fragStart = frag.position();
            const int fragEnd = fragStart + frag.length();
            if (fragEnd <= start || fragStart >= end)
                continue;
            anyFound = true;
            const QStringList tokens = frag.charFormat().property(PropInlineTokens).toStringList();
            if (!tokens.contains(token))
                allHave = false;
        }
        block = block.next();
    }
    return anyFound && allHave;
}

// The format at the caret as text would carry it. Markers, line breaks and
// images are objects of their own that text typed beside them is not part of.
QTextCharFormat textFormatAt(const QTextCursor &cursor)
{
    QTextCharFormat fmt = cursor.charFormat();
    QStringList tokens = fmt.property(PropInlineTokens).toStringList();
    tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const QString &t) {
        return t == QLatin1String("soft") || t.startsWith(QLatin1String("hard:"))
            || t.startsWith(QLatin1String("img:"));
    }), tokens.end());
    fmt.setProperty(PropInlineTokens, tokens);
    fmt.setProperty(PropInlinePrefix, false);
    return fmt;
}

void toggleInline(QTextEdit *editor, const QString &token, const TableCellRect *rect)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    const md::RenderStyle style = md::RenderStyle::of(editor->document());
    const QFont bodyFont = style.body;
    QFont monoFont = bodyFont;
    monoFont.setFamily(QStringLiteral("monospace"));
    const QColor codeBg(0, 0, 0, 20);
    const QColor linkColor(0x2a, 0x6f, 0xdb);

    // Rectangular cell selection: the toggle applies to every cell of the
    // rect (macOS inlineFormattingRanges returns the rect's cell ranges).
    if (rect && rect->multiCell()) {
        const QList<QPair<int, int>> cells = tableCellRectCells(*rect);
        if (cells.size() <= 1)
            return;
        QTextTable *table = rect->table.data();
        // macOS toggleTrait: bold beeps when the rect reaches the header row.
        if (token == Token::strong) {
            for (const auto &rc : cells)
                if (rc.first == 0) {
                    QApplication::beep();
                    return;
                }
        }
        // shouldEnable (macOS): any fragment without the token turns the
        // toggle on for every cell; otherwise it removes everywhere.
        bool anyWithout = false;
        for (const auto &rc : cells) {
            const QTextTableCell cell = table->cellAt(rc.first, rc.second);
            const int cellEnd = cell.lastCursorPosition().position();
            for (QTextBlock b = cell.firstCursorPosition().block();
                 b.isValid() && b.position() <= cellEnd && !anyWithout; b = b.next())
                for (auto it = b.begin(); !it.atEnd(); ++it) {
                    const QTextFragment f = it.fragment();
                    if (!f.isValid() || f.text().isEmpty())
                        continue;
                    if (!f.charFormat().property(PropInlineTokens).toStringList().contains(token)) {
                        anyWithout = true;
                        break;
                    }
                }
        }
        const bool removing = !anyWithout;
        QTextCursor edit = editor->textCursor();
        edit.beginEditBlock();
        for (const auto &rc : cells) {
            const QTextTableCell cell = table->cellAt(rc.first, rc.second);
            forEachFragment(doc, cell.firstCursorPosition().position(),
                            cell.lastCursorPosition().position(),
                            [&](QTextCharFormat &fmt) {
                QStringList tokens = fmt.property(PropInlineTokens).toStringList();
                if (removing)
                    tokens.removeAll(token);
                else if (!tokens.contains(token))
                    tokens.append(token);
                fmt.setProperty(PropInlineTokens, tokens);
                applyVisualFromTokens(fmt, tokens, bodyFont, monoFont, codeBg, linkColor, style.highlightBackground);
            });
        }
        fixupTableBoldInRange(doc, table->firstPosition() - 1, table->lastPosition() + 1);
        edit.endEditBlock();
        return;
    }

    // macOS toggleTrait: bold is refused with a beep when any part of the
    // range lies in a table's header row — header bold is by position,
    // never authored, so toggling it would only add a phantom strong token.
    if (token == Token::strong && rangeInTableHeader(cursor)) {
        QApplication::beep();
        return;
    }

    const bool removing = hasInlineToken(cursor, token);

    cursor.beginEditBlock();

    if (!cursor.hasSelection()) {
        // No selection: toggle the format at the cursor for future typing.
        QTextCharFormat fmt = textFormatAt(cursor);
        QStringList tokens = fmt.property(PropInlineTokens).toStringList();
        if (removing)
            tokens.removeAll(token);
        else if (!tokens.contains(token))
            tokens.append(token);
        fmt.setProperty(PropInlineTokens, tokens);
        applyVisualFromTokens(fmt, tokens, bodyFont, monoFont, codeBg, linkColor, style.highlightBackground);
        cursor.setCharFormat(fmt);
        editor->setTextCursor(cursor);
        cursor.endEditBlock();
        return;
    }

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();

    forEachFragment(doc, start, end, [&](QTextCharFormat &fmt) {
        QStringList tokens = fmt.property(PropInlineTokens).toStringList();
        if (removing)
            tokens.removeAll(token);
        else if (!tokens.contains(token))
            tokens.append(token);
        fmt.setProperty(PropInlineTokens, tokens);
        applyVisualFromTokens(fmt, tokens, bodyFont, monoFont, codeBg, linkColor, style.highlightBackground);
    });

    // applyVisualFromTokens resets the weight; re-assert position bold on
    // any table the selection touched (italic in a header cell must not
    // visually unbold it).
    fixupTableBoldInRange(doc, start, end);
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

void setHeadingLevel(QTextEdit *editor, int level)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    cursor.beginEditBlock();

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();

    QTextBlock block = doc->findBlock(start);
    while (block.isValid() && block.position() <= end) {
        QTextCursor blockCursor(block);
        QTextBlockFormat blockFmt = block.blockFormat();
        QTextCharFormat charFmt = block.charFormat();

        if (blockFmt.intProperty(PropBlockKind) == KindDivider) {
            if (block.position() + block.length() > end)
                break;
            block = block.next();
            continue;
        }
        if (level <= 0) {
            // Body text.
            blockFmt.setProperty(PropBlockKind, KindParagraph);
            blockFmt.setProperty(PropBlockLevel, 0);
            charFmt.setFontWeight(QFont::Normal);
            charFmt.setFontPointSize(md::RenderStyle::of(editor->document()).body.pointSizeF());
        } else {
            // Heading level 1-6. Sizes from the macOS spec: 32/26/22/18/16/15.
            static const qreal sizes[6] = {32, 26, 22, 18, 16, 15};
            const qreal base = md::RenderStyle::of(editor->document()).body.pointSizeF();
            const qreal size = qRound(sizes[qBound(1, level, 6) - 1] * base / 12.0);
            blockFmt.setProperty(PropBlockKind, KindHeading);
            blockFmt.setProperty(PropBlockLevel, level);
            md::setBold(charFmt, true);
            charFmt.setFontPointSize(size);
        }

        blockCursor.setBlockFormat(blockFmt);
        blockCursor.setBlockCharFormat(charFmt);

        // Also update existing fragments in the block to match.
        if (level > 0) {
            QTextCursor selectBlock(block);
            selectBlock.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            QTextCharFormat fragFmt;
            md::setBold(fragFmt, true);
            fragFmt.setFontPointSize(charFmt.fontPointSize());
            selectBlock.mergeCharFormat(fragFmt);
        }

        if (block.position() + block.length() > end)
            break;
        block = block.next();
    }

    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

namespace {
// Defined further below (list editing helpers); used by toggleCodeBlock.
void rewriteListPrefixes(QTextDocument *doc, int listId);
int listIdOfToken(const QString &tok);
int lastItemDepth(const QStringList &path);
} // namespace

// Toggle a code block on the selected blocks. When enabling, sets BlockKind
// to CodeBlock, switches to monospace, and sets a fence. When disabling,
// restores paragraph kind and body font.
//
// macOS toggleCodeBlock (EditorController.swift): both directions run
// clearStructuralBlockState — the paragraph leaves any list and quote
// membership entirely (listKind/listLevel/listNumber, blockquote keys and
// heading level are all block attribute keys) — and strips the rendered
// list prefix ("so code doesn't inherit a leftover bullet"). The port does
// the same: the marker prefix fragment is removed, i:/q: path tokens and
// the group/level properties are cleared, and the affected lists are
// renumbered (rewriteListPrefixes restarts numbering at the gap, matching
// the positional serializer). Deviation: macOS keeps explicit per-paragraph
// list numbers, so its tail list keeps the old numbers; the Linux serializer
// numbers each contiguous run positionally from its token start, so the
// tail renumbers from 1 — the port's existing split-list semantics.
void toggleCodeBlock(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();

    // Check if the first selected block is already a code block.
    QTextBlock firstBlock = doc->findBlock(start);
    const bool enabling = firstBlock.blockFormat().intProperty(PropBlockKind) != KindCodeBlock;

    cursor.beginEditBlock();

    // Collect the selected blocks up front: prefix removal shifts positions
    // and raw position ints do not auto-adjust.
    QList<QTextBlock> blocks;
    for (QTextBlock b = firstBlock; b.isValid() && b.position() <= end; b = b.next()) {
        blocks.append(b);
        if (b.position() + b.length() > end)
            break;
    }

    QSet<int> affectedLists;
    const int rawId = enabling ? md::nextGroupId() : 0;
    for (const QTextBlock &block : blocks) {
        QTextCursor blockCursor(block);
        QTextBlockFormat blockFmt = block.blockFormat();
        QTextCharFormat charFmt = block.charFormat();

        // Code leaves the list it was in but stays in its quote.
        {
            auto it = block.begin();
            if (!it.atEnd()) {
                const QTextFragment frag = it.fragment();
                if (frag.isValid() && frag.charFormat().boolProperty(PropInlinePrefix)) {
                    QTextCursor del(doc);
                    del.setPosition(frag.position());
                    del.setPosition(frag.position() + frag.length(),
                                    QTextCursor::KeepAnchor);
                    del.removeSelectedText();
                }
            }
        }
        QStringList kept;
        const QStringList path = blockFmt.property(PropBlockPath).toStringList();
        for (const QString &tok : path) {
            if (tok.startsWith(QLatin1String("i:")) && enabling)
                affectedLists.insert(listIdOfToken(tok));
            else
                kept.append(tok);
        }
        blockFmt.setProperty(PropBlockPath, kept);
        blockFmt.setProperty(PropBlockGroupId, 0);
        blockFmt.setProperty(PropBlockGroupKind, GroupNone);
        blockFmt.setProperty(PropBlockMarkerKind, MarkerNone);
        blockFmt.setProperty(PropBlockLevel, 0);

        if (enabling) {
            blockFmt.setProperty(PropBlockKind, KindCodeBlock);
            blockFmt.setProperty(PropBlockRawId, rawId);
            blockFmt.setProperty(PropBlockFence, QStringLiteral("```"));
            blockFmt.setProperty(PropBlockInfo, QString());
            // Monospace font, slightly smaller.
            QFont mono = md::RenderStyle::of(editor->document()).body;
            mono.setFamily(QStringLiteral("monospace"));
            mono.setPointSizeF(qMax(6.0, md::RenderStyle::of(editor->document()).body.pointSizeF() - 1.0));
            charFmt.setFont(mono);
            // Extracted blocks are top-level: the code indent from zero,
            // not the old list/quote nesting margin plus the indent.
        } else {
            blockFmt.setProperty(PropBlockKind, KindParagraph);
            blockFmt.setProperty(PropBlockRawId, 0);
            blockFmt.setProperty(PropBlockFence, QString());
            blockFmt.setProperty(PropBlockInfo, QString());
            charFmt.setFont(md::RenderStyle::of(editor->document()).body);
        }

        blockCursor.setBlockFormat(blockFmt);
        blockCursor.setBlockCharFormat(charFmt);

        // Update all fragments in the block.
        QTextCursor selectBlock(block);
        selectBlock.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        selectBlock.mergeCharFormat(charFmt);
    }

    for (int listId : affectedLists)
        rewriteListPrefixes(doc, listId);

    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

// Toggle a blockquote on the selected blocks. When enabling, adds a quote
// path token and sets group properties. When disabling, removes them.
void toggleQuote(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();

    QTextBlock firstBlock = doc->findBlock(start);
    const QStringList firstPath = firstBlock.blockFormat().property(PropBlockPath).toStringList();
    const bool enabling = std::none_of(firstPath.begin(), firstPath.end(),
        [](const QString &t) { return t.startsWith(QLatin1String("q:")); });

    cursor.beginEditBlock();

    const int quoteId = enabling ? md::nextGroupId() : 0;
    const QString quoteToken = QStringLiteral("q:%1").arg(quoteId);

    // A list is quoted or unquoted as a whole.
    const auto listOf = [](const QTextBlock &b) {
        for (const QString &t : b.blockFormat().property(PropBlockPath).toStringList())
            if (t.startsWith(QLatin1String("i:")))
                return t.section(QLatin1Char(':'), 1, 1);
        return QString();
    };
    QTextBlock lastBlock = doc->findBlock(end);
    while (!listOf(firstBlock).isEmpty() && listOf(firstBlock.previous()) == listOf(firstBlock))
        firstBlock = firstBlock.previous();
    while (!listOf(lastBlock).isEmpty() && lastBlock.next().isValid()
           && listOf(lastBlock.next()) == listOf(lastBlock))
        lastBlock = lastBlock.next();
    const int lastPosition = qMax(end, lastBlock.position());

    QTextBlock block = firstBlock;
    while (block.isValid() && block.position() <= lastPosition) {
        QTextCursor blockCursor(block);
        QTextBlockFormat blockFmt = block.blockFormat();
        QStringList path = blockFmt.property(PropBlockPath).toStringList();

        if (enabling) {
            path.prepend(quoteToken); // the quote wraps any list, as in "> - item"
            blockFmt.setProperty(PropBlockPath, path);
            blockFmt.setProperty(PropBlockGroupId, quoteId);
            blockFmt.setProperty(PropBlockGroupKind, GroupQuote);
            blockFmt.setProperty(PropBlockMarkerKind, MarkerNone);
        } else {
            // Leave the innermost quote only.
            for (int i = path.size() - 1; i >= 0; --i) {
                if (path[i].startsWith(QLatin1String("q:"))) {
                    path.removeAt(i);
                    break;
                }
            }
            blockFmt.setProperty(PropBlockPath, path);
            blockFmt.setProperty(PropBlockGroupId, 0);
            blockFmt.setProperty(PropBlockGroupKind, GroupNone);
        }

        blockCursor.setBlockFormat(blockFmt);

        if (block.position() + block.length() > lastPosition)
            break;
        block = block.next();
    }

    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

// Toggle a list on the selected blocks. `type` is "bullet", "numbered", or
// "task". When enabling, adds list path tokens, inserts marker prefixes, and
// sets hanging indents. When disabling, removes all list formatting.
void toggleList(QTextEdit *editor, const QString &type)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();

    // Collect all blocks in the selection first. Process in REVERSE order
    // so that inserting prefixes at earlier blocks doesn't shift the
    // positions of blocks not yet processed.
    QList<QTextBlock> blocks;
    {
        QTextBlock b = doc->findBlock(start);
        while (b.isValid() && b.position() <= end) {
            if (b.blockFormat().intProperty(PropBlockKind) != KindDivider)
                blocks.prepend(b); // prepend for reverse order
            if (b.position() + b.length() > end)
                break;
            b = b.next();
        }
    }
    if (blocks.isEmpty())
        return;

    const int firstGroupKind = blocks.first().blockFormat().intProperty(PropBlockGroupKind);
    const bool isAlreadyList = (firstGroupKind == GroupListTight || firstGroupKind == GroupListLoose);
    const bool enabling = !isAlreadyList;

    const bool ordered = (type == QLatin1String("numbered"));
    const bool isTask = (type == QLatin1String("task"));
    const int wanted = isTask ? MarkerTask : ordered ? MarkerNumbered : MarkerBullet;

    cursor.beginEditBlock();

    // A list of another type is converted in place, keeping its nesting.
    if (isAlreadyList && blocks.first().blockFormat().intProperty(PropBlockMarkerKind) != wanted) {
        const auto convert = [&](const QTextBlock &b, int depth, const QString &listId) {
            QTextBlockFormat bf = b.blockFormat();
            QStringList path = bf.property(PropBlockPath).toStringList();
            QStringList parts = path.value(depth).split(QLatin1Char(':'));
            if (parts.size() < 8 || parts[1] != listId)
                return false;
            parts[3] = ordered ? QStringLiteral("1") : QStringLiteral("0");
            parts[4] = ordered ? QStringLiteral(".") : QStringLiteral("-");
            parts[7] = !isTask ? QStringLiteral("0")
                : parts[7] == QLatin1String("2") ? QStringLiteral("2") : QStringLiteral("1");
            path[depth] = parts.join(QLatin1Char(':'));
            bf.setProperty(PropBlockPath, path);
            QTextCursor(b).setBlockFormat(bf);
            return true;
        };
        for (const QTextBlock &block : blocks) {
            const QStringList path = block.blockFormat().property(PropBlockPath).toStringList();
            const int depth = lastItemDepth(path);
            if (depth < 0)
                continue;
            const QString listId = path[depth].section(QLatin1Char(':'), 1, 1);
            const auto member = [&](const QTextBlock &b) {
                return b.isValid() && b.blockFormat().property(PropBlockPath).toStringList()
                        .value(depth).section(QLatin1Char(':'), 1, 1) == listId;
            };
            for (QTextBlock b = block; member(b); b = b.previous())
                convert(b, depth, listId);
            for (QTextBlock b = block.next(); member(b); b = b.next())
                convert(b, depth, listId);
        }
        cursor.endEditBlock();
        return;
    }

    const int listId = enabling ? md::nextGroupId() : 0;
    const qreal ptToPx = 4.0 / 3.0; // 96 DPI
    // For numbered lists processed in reverse, compute the number from the
    // total count so the first block gets "1.", second gets "2.", etc.
    const int totalBlocks = blocks.size();
    int reverseIndex = 0;
    for (const QTextBlock &block : blocks) {
        QTextBlockFormat blockFmt = block.blockFormat();
        QStringList path = blockFmt.property(PropBlockPath).toStringList();

        if (enabling) {
            // A list item holds body text: code lines become paragraphs.
            const int kind = blockFmt.intProperty(PropBlockKind);
            if (kind == KindCodeBlock || kind == KindHtml || kind == KindFrontmatter) {
                blockFmt.setProperty(PropBlockKind, KindParagraph);
                blockFmt.setProperty(PropBlockRawId, 0);
            }
            while (!path.isEmpty() && path.last().startsWith(QLatin1String("i:")))
                path.removeLast();

            // Build the list item path token.
            const int itemId = md::nextGroupId();
            const QChar marker = ordered ? QLatin1Char('.') : QLatin1Char('-');
            const int taskState = isTask ? 1 : 0;
            const QString itemToken = QStringLiteral("i:%1:%2:%3:%4:%5:%6:%7")
                .arg(listId).arg(itemId).arg(ordered ? 1 : 0).arg(marker)
                .arg(1).arg(0).arg(taskState);
            path.append(itemToken);

            blockFmt.setProperty(PropBlockPath, path);
            blockFmt.setProperty(PropBlockGroupId, listId);
            blockFmt.setProperty(PropBlockGroupKind, GroupListTight);
            blockFmt.setProperty(PropBlockMarkerKind,
                isTask ? MarkerTask : ordered ? MarkerNumbered : MarkerBullet);

            // Remove any existing prefix first.
            auto it = block.begin();
            if (!it.atEnd()) {
                const QTextFragment frag = it.fragment();
                if (frag.charFormat().boolProperty(PropInlinePrefix)) {
                    QTextCursor delCursor(doc);
                    delCursor.setPosition(frag.position());
                    delCursor.setPosition(frag.position() + frag.length(),
                                          QTextCursor::KeepAnchor);
                    delCursor.removeSelectedText();
                }
            }

            // Insert the new prefix.
            QString prefix;
            if (isTask)
                prefix = QStringLiteral("\u2610\t");
            else if (ordered)
                prefix = QString::number(totalBlocks - reverseIndex) + QStringLiteral(".\t");
            else
                prefix = QStringLiteral("\u2022\t");

            QTextCursor prefixCursor(doc);
            prefixCursor.setPosition(block.position());
            QTextCharFormat prefixFmt = block.charFormat();
            prefixFmt.setProperty(PropInlinePrefix, true);
            if (isTask)
                prefixFmt.setForeground(Qt::transparent);
            prefixCursor.insertText(prefix, prefixFmt);

            // Set block format AFTER text mutation (insertText can reset it).
            QTextCursor fmtCursor(block);
            fmtCursor.setBlockFormat(blockFmt);
        } else {
            while (!path.isEmpty() && path.last().startsWith(QLatin1String("i:")))
                path.removeLast();
            blockFmt.setProperty(PropBlockPath, path);
            blockFmt.setProperty(PropBlockGroupId, 0);
            blockFmt.setProperty(PropBlockGroupKind, GroupNone);
            blockFmt.setProperty(PropBlockMarkerKind, MarkerNone);

            // Remove the prefix fragment first.
            auto it = block.begin();
            if (!it.atEnd()) {
                const QTextFragment frag = it.fragment();
                if (frag.charFormat().boolProperty(PropInlinePrefix)) {
                    QTextCursor delCursor(doc);
                    delCursor.setPosition(frag.position());
                    delCursor.setPosition(frag.position() + frag.length(),
                                          QTextCursor::KeepAnchor);
                    delCursor.removeSelectedText();
                }
            }

            // Set block format AFTER text mutation.
            QTextCursor fmtCursor(block);
            fmtCursor.setBlockFormat(blockFmt);
        }

        ++reverseIndex;
    }

    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

// ------------------------------------------------------------- list indent
//
// Tab/Shift-Tab list indent and outdent. Nesting lives in the BlockPath
// item tokens ("i:listId:itemId:ordered:marker:start:loose:task"), and
// documentToModel rebuilds the tree from document order plus token
// grouping, so the document order must always match the tree order:
//
// - Indent is pure token surgery: the item's blocks stay in place and
//   re-tokenize under their previous sibling, which keeps them consecutive
//   with that sibling's subtree.
// - Outdent re-tokenizes the item into the outer list. When the item's
//   subtree closes its parent item, the document order already matches;
//   when it sits mid-parent, the item's text is moved after the parent's
//   subtree (insert the copy first, then delete the original, so every
//   bail-out check happens before any mutation).
//
// Marker prefixes are literal text fragments flagged InlinePrefix; after
// the surgery a pass rewrites them, renumbering numbered lists.

namespace {

// A top-level document node in document order: a text block or a table
// frame, with the Markdown path its format properties carry.
struct Node
{
    QTextBlock block;           // valid for block nodes
    QTextTable *table = nullptr; // valid for table nodes
    QStringList path;
};

QList<Node> documentNodes(QTextDocument *doc)
{
    QList<Node> nodes;
    for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it) {
        if (it.currentBlock().isValid()) {
            const QTextBlock b = it.currentBlock();
            nodes.push_back({b, nullptr, b.blockFormat().property(PropBlockPath).toStringList()});
        } else if (auto *t = qobject_cast<QTextTable *>(it.currentFrame())) {
            const QTextBlock first = t->cellAt(0, 0).firstCursorPosition().block();
            nodes.push_back({QTextBlock(), t,
                             first.blockFormat().property(PropBlockPath).toStringList()});
        }
    }
    return nodes;
}

QStringList tokenParts(const QString &tok) { return tok.split(QLatin1Char(':')); }

int listIdOfToken(const QString &tok) { return tokenParts(tok).value(1).toInt(); }

bool pathStartsWith(const QStringList &path, const QStringList &prefix)
{
    if (path.size() < prefix.size())
        return false;
    for (int i = 0; i < prefix.size(); ++i)
        if (path[i] != prefix[i])
            return false;
    return true;
}

int lastItemDepth(const QStringList &path)
{
    for (int i = path.size() - 1; i >= 0; --i)
        if (path[i].startsWith(QLatin1String("i:")))
            return i;
    return -1;
}

int markerKindOfToken(const QString &tok)
{
    const QStringList p = tokenParts(tok);
    if (p.value(7) != QLatin1String("0"))
        return MarkerTask;
    if (p.value(3) == QLatin1String("1"))
        return MarkerNumbered;
    return MarkerBullet;
}

// Bullet glyph cycled by 1-based list nesting depth (macOS: •, ◦, ▪).
QString bulletGlyphForDepth(int listDepth)
{
    static const QChar glyphs[3] = {QChar(0x2022), QChar(0x25E6), QChar(0x25AA)};
    return QString(glyphs[qMax(0, listDepth - 1) % 3]);
}

// Marker prefix text for an item token at sequential position `number` and
// 1-based list nesting depth `listDepth` (tab-aligned to the hanging indent).
QString prefixTextFor(const QString &tok, int number, int listDepth)
{
    const QStringList p = tokenParts(tok);
    QString prefix;
    switch (p.value(7).toInt()) {
    case 2:
        prefix = QStringLiteral("\u2611");
        break;
    case 1:
        prefix = QStringLiteral("\u2610");
        break;
    default:
        prefix = p.value(3) == QLatin1String("1")
                     ? QString::number(number) + p.value(4)
                     : bulletGlyphForDepth(listDepth);
        break;
    }
    return prefix + QLatin1Char('\t');
}

// Locate an item's nodes fresh by its token: the contiguous node range
// whose path starts with the item's prefix, and the token's depth.
bool findItemNodes(const QList<Node> &nodes, const QString &itemTok,
                   int &depth, int &first, int &last)
{
    for (int i = 0; i < nodes.size(); ++i) {
        const int k = nodes[i].path.indexOf(itemTok);
        if (k < 0)
            continue;
        depth = k;
        const QStringList prefix = nodes[i].path.mid(0, k + 1);
        first = last = -1;
        for (int j = 0; j < nodes.size(); ++j) {
            if (pathStartsWith(nodes[j].path, prefix)) {
                if (first < 0)
                    first = j;
                last = j;
            }
        }
        return first >= 0;
    }
    return false;
}

// Update the path of a table nested in a moved item.
void setTableCellPaths(QTextTable *table, const QStringList &newPath)
{
    for (int r = 0; r < table->rows(); ++r) {
        for (int c = 0; c < table->columns(); ++c) {
            const QTextTableCell cell = table->cellAt(r, c);
            const int lastPos = cell.lastCursorPosition().position();
            for (QTextBlock b = cell.firstCursorPosition().block();
                 b.isValid() && b.position() <= lastPos; b = b.next()) {
                QTextBlockFormat fmt = b.blockFormat();
                fmt.setProperty(PropBlockPath, newPath);
                QTextCursor bc(b);
                bc.setBlockFormat(fmt);
            }
        }
    }
}

// An empty body line outside every container.
bool isBlankLine(const QTextBlock &b)
{
    return b.isValid() && b.length() == 1
        && b.blockFormat().intProperty(PropBlockKind) == KindParagraph
        && b.blockFormat().property(PropBlockPath).toStringList().isEmpty();
}

// The block the document needs above a table shows as a line only when the
// user opened it.
void setLineOpen(const QTextBlock &b, bool open)
{
    QTextBlockFormat f = b.blockFormat();
    if (open)
        f.setProperty(md::BlockOpened, true);
    else
        f.clearProperty(md::BlockOpened);
    QTextCursor(b).setBlockFormat(f);
}

void setNodePath(const Node &n, const QStringList &newPath)
{
    if (n.block.isValid()) {
        QTextBlockFormat f = n.block.blockFormat();
        f.setProperty(PropBlockPath, newPath);
        QTextCursor c(n.block);
        c.setBlockFormat(f);
    } else if (n.table) {
        setTableCellPaths(n.table, newPath);
    }
}

// Indent one list item under its previous sibling. Returns false when the
// item has no previous sibling in the same list.
bool indentItem(QTextDocument *doc, const QString &itemTok, QSet<int> &affectedLists)
{
    const QList<Node> nodes = documentNodes(doc);
    int d = -1, first = -1, last = -1;
    if (!findItemNodes(nodes, itemTok, d, first, last))
        return false;

    const QStringList itemPath = nodes[first].path.mid(0, d + 1);
    const QString xTok = itemPath[d];
    const QStringList xp = tokenParts(xTok);
    const int xListId = xp.value(1).toInt();
    const QStringList parentPrefix = itemPath.mid(0, d);

    // Previous sibling: nearest preceding node of the same list and parent.
    QString prevTok;
    for (int i = first - 1; i >= 0; --i) {
        const QStringList &p = nodes[i].path;
        if (p.size() <= d || !pathStartsWith(p, parentPrefix))
            break;
        if (p[d] == xTok)
            continue;
        if (p[d].startsWith(QLatin1String("i:")) && listIdOfToken(p[d]) == xListId) {
            prevTok = p[d];
            break;
        }
        break;
    }
    if (prevTok.isEmpty())
        return false;

    // Join the previous sibling's trailing nested list when it is of the
    // same type (ordered flag, marker char, looseness), so repeated indents
    // merge into one list instead of stacking adjacent ones.
    int newListId = 0;
    QStringList newType; // ordered, marker, start, loose, task
    const Node &prevNode = nodes[first - 1];
    if (prevNode.path.size() > d + 1 && prevNode.path[d] == prevTok
        && prevNode.path[d + 1].startsWith(QLatin1String("i:"))) {
        const QStringList pp = tokenParts(prevNode.path[d + 1]);
        if (pp.value(3) == xp.value(3) && pp.value(4) == xp.value(4)
            && pp.value(6) == xp.value(6)) {
            newListId = pp.value(1).toInt();
            newType = {pp.value(3), pp.value(4), pp.value(5), pp.value(6), xp.value(7)};
        }
    }
    if (newListId == 0) {
        newListId = md::nextGroupId();
        // A nested numbered list restarts at 1; everything else is inherited.
        newType = {xp.value(3), xp.value(4), QStringLiteral("1"), xp.value(6), xp.value(7)};
    }
    const QString newTok = QStringLiteral("i:%1:%2:%3:%4:%5:%6:%7")
                               .arg(newListId)
                               .arg(md::nextGroupId())
                               .arg(newType[0])
                               .arg(newType[1])
                               .arg(newType[2])
                               .arg(newType[3])
                               .arg(newType[4]);

    affectedLists.insert(xListId);
    affectedLists.insert(newListId);

    const int newGroupKind = newType[3] == QLatin1String("1") ? GroupListLoose : GroupListTight;
    const int newMarkerKind = markerKindOfToken(newTok);

    for (int i = first; i <= last; ++i) {
        const Node &n = nodes[i];
        const QStringList newPath =
            n.path.mid(0, d) + QStringList{prevTok, newTok} + n.path.mid(d + 1);
        if (n.block.isValid()) {
            QTextBlockFormat fmt = n.block.blockFormat();
            fmt.setProperty(PropBlockPath, newPath);
            if (n.path.size() == d + 1) { // direct block of the item
                fmt.setProperty(PropBlockGroupId, newListId);
                fmt.setProperty(PropBlockGroupKind, newGroupKind);
                fmt.setProperty(PropBlockMarkerKind, newMarkerKind);
            }
            QTextCursor c(n.block);
            c.setBlockFormat(fmt);
        } else if (n.table) {
            setTableCellPaths(n.table, newPath);
        }
    }
    return true;
}

// Outdent one list item into the outer list, directly after its parent
// item. Returns false when the item cannot be outdented.
bool outdentItem(QTextEdit *editor, const QString &itemTok, QSet<int> &affectedLists)
{
    QTextDocument *doc = editor->document();
    const QList<Node> nodes = documentNodes(doc);
    int d = -1, first = -1, last = -1;
    if (!findItemNodes(nodes, itemTok, d, first, last))
        return false;
    if (d < 1)
        return false; // top-level item: no outer list to join

    const QStringList itemPath = nodes[first].path.mid(0, d + 1);
    const QString xTok = itemPath[d];
    const QString parentTok = itemPath[d - 1];
    if (!parentTok.startsWith(QLatin1String("i:")))
        return false; // parent context is a quote, not a list item
    const QStringList xp = tokenParts(xTok);
    const QStringList pp = tokenParts(parentTok);
    const int xListId = xp.value(1).toInt();
    const int outerListId = pp.value(1).toInt();
    if (outerListId == xListId)
        return false; // defensive: malformed nesting

    // The item joins the outer list directly after its parent item,
    // adopting the outer list's type but keeping its own task state.
    const QString newTok = QStringLiteral("i:%1:%2:%3:%4:%5:%6:%7")
                               .arg(outerListId)
                               .arg(md::nextGroupId())
                               .arg(pp.value(3))
                               .arg(pp.value(4))
                               .arg(pp.value(5))
                               .arg(pp.value(6))
                               .arg(xp.value(7));

    affectedLists.insert(outerListId);
    affectedLists.insert(xListId);

    const int newGroupKind = pp.value(6) == QLatin1String("1") ? GroupListLoose : GroupListTight;
    const int newMarkerKind = markerKindOfToken(newTok);
    const QStringList parentPrefix = itemPath.mid(0, d);

    const auto newPathFor = [&](const QStringList &p) {
        return p.mid(0, d - 1) + QStringList{newTok} + p.mid(d + 1);
    };
    const auto transformFormat = [&](QTextBlockFormat fmt, const QStringList &oldPath) {
        fmt.setProperty(PropBlockPath, newPathFor(oldPath));
        if (oldPath.size() == d + 1) {
            fmt.setProperty(PropBlockGroupId, outerListId);
            fmt.setProperty(PropBlockGroupKind, newGroupKind);
            fmt.setProperty(PropBlockMarkerKind, newMarkerKind);
        }
        return fmt;
    };

    // What follows inside the parent item now follows this item, so it goes
    // along as its content: no text moves and the order never changes.
    const QStringList outer = itemPath.mid(0, d - 1);
    for (int i = first; i < nodes.size(); ++i) {
        const Node &n = nodes[i];
        if (i > last && !pathStartsWith(n.path, parentPrefix))
            break;
        const QStringList path = i > last ? outer + QStringList{newTok} + n.path.mid(d)
                                          : newPathFor(n.path);
        if (n.table) {
            setTableCellPaths(n.table, path);
        } else {
            QTextBlockFormat fmt = i > last ? n.block.blockFormat()
                                            : transformFormat(n.block.blockFormat(), n.path);
            fmt.setProperty(PropBlockPath, path);
            QTextCursor(n.block).setBlockFormat(fmt);
        }
    }
    return true;
}

// Rewrite the marker prefix of every item of list `listId` to match its
// token and sequential position. Prefixes are literal text fragments
// flagged InlinePrefix (skipped by the serializer), so this renumbers
// numbered lists and re-pads markers after indent/outdent surgery.
void rewriteListPrefixes(QTextDocument *doc, int listId)
{
    const QList<Node> nodes = documentNodes(doc);

    struct Group
    {
        int depth;
        QString tok;
        int first;
        int last;
    };
    QList<Group> groups;
    for (int i = 0; i < nodes.size(); ++i) {
        int k = -1;
        for (int j = 0; j < nodes[i].path.size(); ++j) {
            if (nodes[i].path[j].startsWith(QLatin1String("i:"))
                && listIdOfToken(nodes[i].path[j]) == listId) {
                k = j;
                break;
            }
        }
        if (k < 0)
            continue;
        const QString tok = nodes[i].path[k];
        if (!groups.isEmpty() && groups.last().depth == k && groups.last().tok == tok
            && groups.last().last == i - 1) {
            groups.last().last = i;
        } else {
            groups.push_back({k, tok, i, i});
        }
    }

    struct Target
    {
        int pos;
        int len;
        QString text;
        QTextCharFormat fmt;
    };
    QList<Target> targets;
    int ordinal = 0;
    int prevLast = -2;
    for (int gi = 0; gi < groups.size(); ++gi) {
        const Group &g = groups[gi];
        // A gap starts a new run: numbering restarts from that run's own
        // token start (the serializer numbers each contiguous run
        // positionally from its first token's start part).
        if (g.first != prevLast + 1)
            ordinal = 0;
        const int number = tokenParts(g.tok).value(5).toInt() + ordinal;
        for (int i = g.first; i <= g.last; ++i) {
            const Node &n = nodes[i];
            if (!n.block.isValid() || n.path.size() != g.depth + 1)
                continue;
            auto it = n.block.begin();
            if (it.atEnd())
                continue;
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || !frag.charFormat().boolProperty(PropInlinePrefix))
                continue;
            int listDepth = 0;
            for (int j = 0; j <= g.depth; ++j)
                if (n.path[j].startsWith(QLatin1String("i:")))
                    ++listDepth;
            Target t;
            t.pos = frag.position();
            t.len = frag.length();
            t.text = prefixTextFor(g.tok, number, listDepth);
            t.fmt = frag.charFormat();
            if (markerKindOfToken(g.tok) == MarkerTask)
                t.fmt.setForeground(Qt::transparent);
            targets.push_back(t);
            break;
        }
        ++ordinal;
        prevLast = g.last;
    }

    // Reverse order so earlier positions stay valid while mutating.
    for (int i = targets.size() - 1; i >= 0; --i) {
        const Target &t = targets[i];
        QTextCursor c(doc);
        c.setPosition(t.pos);
        c.setPosition(t.pos + t.len, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setPosition(t.pos);
        QTextCharFormat fmt = t.fmt;
        fmt.setProperty(PropInlinePrefix, true);
        c.insertText(t.text, fmt);
    }
}

} // namespace

void renumberList(QTextDocument *doc, const QStringList &path)
{
    for (const QString &tok : path) {
        if (tok.startsWith(QLatin1String("i:")))
            rewriteListPrefixes(doc, listIdOfToken(tok));
    }
}

void toggleTask(QTextDocument *doc, const QTextBlock &block)
{
    const QStringList path = block.blockFormat().property(PropBlockPath).toStringList();
    const int depth = lastItemDepth(path);
    if (depth < 0)
        return;
    const QString item = path[depth];
    QStringList parts = item.split(QLatin1Char(':'));
    if (parts.size() < 8 || (parts[7] != QLatin1String("1") && parts[7] != QLatin1String("2")))
        return;
    parts[7] = parts[7] == QLatin1String("1") ? QStringLiteral("2") : QStringLiteral("1");
    const QString toggled = parts.join(QLatin1Char(':'));

    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    // Every block of the item carries its token.
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        QTextBlockFormat format = b.blockFormat();
        QStringList tokens = format.property(PropBlockPath).toStringList();
        const int i = tokens.indexOf(item);
        if (i < 0)
            continue;
        tokens[i] = toggled;
        format.setProperty(PropBlockPath, tokens);
        QTextCursor(b).setBlockFormat(format);
    }
    renumberList(doc, {toggled});
    cursor.endEditBlock();
}

bool handleListTabKey(QTextEdit *editor, bool shift)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();

    const QTextBlockFormat cursorFmt = cursor.block().blockFormat();
    const int cursorGroup = cursorFmt.intProperty(PropBlockGroupKind);
    const int cursorKind = cursorFmt.intProperty(PropBlockKind);
    const bool cursorInListRow = (cursorGroup == GroupListTight || cursorGroup == GroupListLoose)
                                 && (cursorKind == KindParagraph || cursorKind == KindHeading);

    // Nodes touched by the cursor or selection.
    const QList<Node> nodes = documentNodes(doc);
    int from = -1, to = -1;
    if (cursor.hasSelection()) {
        const int start = cursor.selectionStart();
        const int end = cursor.selectionEnd();
        for (int i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].block.isValid())
                continue;
            const int bStart = nodes[i].block.position();
            if (bStart + nodes[i].block.length() > start && bStart < end) {
                if (from < 0)
                    from = i;
                to = i;
            }
        }
    } else {
        for (int i = 0; i < nodes.size(); ++i) {
            if (nodes[i].block == cursor.block()) {
                from = to = i;
                break;
            }
        }
    }
    if (from < 0)
        return false;

    // Distinct list items in range, in document order.
    QStringList targets;
    for (int i = from; i <= to; ++i) {
        const Node &n = nodes[i];
        if (!n.block.isValid())
            continue;
        const QTextBlockFormat f = n.block.blockFormat();
        const int g = f.intProperty(PropBlockGroupKind);
        if (g != GroupListTight && g != GroupListLoose)
            continue;
        const int k = f.intProperty(PropBlockKind);
        if (k != KindParagraph && k != KindHeading)
            continue;
        const int d = lastItemDepth(n.path);
        if (d < 0)
            continue;
        if (!targets.contains(n.path[d]))
            targets.push_back(n.path[d]);
    }
    if (targets.isEmpty())
        return cursorInListRow; // swallow the key inside list rows; default elsewhere

    QSet<int> affectedLists;
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    if (shift) {
        // Reverse document order: outdenting an upper item first would
        // leapfrog a lower one that is processed later.
        for (int i = targets.size() - 1; i >= 0; --i)
            outdentItem(editor, targets[i], affectedLists);
    } else {
        for (const QString &tok : targets)
            indentItem(doc, tok, affectedLists);
    }
    for (int listId : affectedLists)
        rewriteListPrefixes(doc, listId);
    edit.endEditBlock();
    return true;
}

// ------------------------------------------------- block boundary joins
//
// Backspace/Delete at block boundaries, ported from the macOS behavior
// (ParagraphJoinTests, ListExitTests, BlockBoundaryTests). The invariant:
// a join leaves one consistently styled paragraph — the side with content
// survives and its block style wins in both directions; a heading's text
// joining into body sheds its heading format; a list item's marker is
// removed when its text joins elsewhere. Dividers are deleted whole,
// tables are stepped over, never merged.

namespace {

// Length of the leading marker-prefix fragment, 0 when the block has none.
int prefixLength(const QTextBlock &block)
{
    auto it = block.begin();
    if (it.atEnd())
        return 0;
    const QTextFragment f = it.fragment();
    if (f.isValid() && f.charFormat().boolProperty(PropInlinePrefix))
        return f.length();
    return 0;
}

// Leaf block kinds that can absorb or donate text in a join.
bool isJoinable(const QTextBlock &block)
{
    const int kind = block.blockFormat().intProperty(PropBlockKind);
    return kind == KindParagraph || kind == KindHeading || kind == KindCodeBlock
           || kind == KindHtml;
}

QString lastQuoteToken(const QStringList &path)
{
    for (int i = path.size() - 1; i >= 0; --i)
        if (path[i].startsWith(QLatin1String("q:")))
            return path[i];
    return QString();
}

// The surviving block's base char format: family and size from its first
// plain text fragment, weight and decoration reset per block kind so
// token-driven styling of that fragment does not leak into joined text.
QTextCharFormat joinBaseFormat(const QTextBlock &block)
{
    QTextCharFormat base;
    bool found = false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid() || f.text().isEmpty())
            continue;
        if (f.charFormat().boolProperty(PropInlinePrefix))
            continue;
        if (!found) {
            base = f.charFormat();
            found = true;
        }
        if (!f.charFormat().property(PropInlineTokens).toStringList().contains(
                QStringLiteral("code"))) {
            base = f.charFormat();
            break;
        }
    }
    if (!found)
        base = block.charFormat();
    const int kind = block.blockFormat().intProperty(PropBlockKind);
    md::setBold(base, kind == KindHeading);
    base.setFontItalic(false);
    base.setFontStrikeOut(false);
    base.setFontUnderline(false);
    base.setAnchor(false);
    base.setAnchorHref(QString());
    base.setForeground(QColor());
    base.setBackground(Qt::transparent);
    base.setProperty(PropInlinePrefix, false);
    base.setProperty(PropInlineTokens, QStringList());
    return base;
}

// A joined fragment keeps its own inline tokens but takes the survivor's
// base font, so heading text joining into body is demoted and body text
// joining into a heading or code line is promoted.
QTextCharFormat rebasedFormat(const QTextCharFormat &frag, const QTextCharFormat &base)
{
    QTextCharFormat out = base;
    const QStringList tokens = frag.property(PropInlineTokens).toStringList();
    out.setProperty(PropInlineTokens, tokens);
    for (const QString &tok : tokens) {
        if (tok.startsWith(QLatin1String("strong:"))) {
            md::setBold(out, true);
        } else if (tok.startsWith(QLatin1String("em:"))) {
            out.setFontItalic(true);
        } else if (tok == QLatin1String("strike")) {
            out.setFontStrikeOut(true);
        } else if (tok == QLatin1String("underline")) {
            out.setFontUnderline(true);
        } else if (tok == QLatin1String("highlight")) {
            out.setBackground(frag.background());
        } else if (tok == QLatin1String("code")) {
            out.setFontFamilies({QStringLiteral("monospace")});
            out.setBackground(QColor(0, 0, 0, 20));
        } else if (tok.startsWith(QLatin1String("link:"))
                   || tok.startsWith(QLatin1String("auto:"))) {
            const QString url = tok.mid(5).split(QChar(0x1f)).value(0);
            out.setAnchor(true);
            out.setAnchorHref(url);
            out.setFontUnderline(true);
            out.setForeground(QColor(0x2a, 0x6f, 0xdb));
        }
    }
    return out;
}

// Remove a top-level text block from the document. When the block carried
// a list item token that no other block references anymore, the item's
// remaining children are promoted one level. Returns the number of
// characters removed and records affected list ids in `affected`.
int eliminateBlock(QTextDocument *doc, const QTextBlock &block, QSet<int> &affected)
{
    const QTextBlockFormat fmt = block.blockFormat();
    const QStringList path = fmt.property(PropBlockPath).toStringList();
    const int d = lastItemDepth(path);
    const QString itemTok = d >= 0 ? path[d] : QString();

    const int start = block.position();
    const int end = start + block.length();
    int removed = 0;
    // Removing the separator in front of a table would take the table along.
    if (end < doc->characterCount() && !tableAtPosition(doc, end)) {
        // Mid-document: deleting text + trailing separator removes the
        // block cleanly (verified empirically).
        QTextCursor del(doc);
        del.setPosition(start);
        del.setPosition(end, QTextCursor::KeepAnchor);
        del.removeSelectedText();
        removed = end - start;
    } else {
        // Last block (position + length == characterCount() is not a valid
        // cursor position) or right before a table. Merge the block into the previous one by
        // deleting the preceding separator along with the text (the
        // previous block keeps its format), then re-assert that format. A block
        // with no text before it can only be cleared in place; the empty
        // paragraph round-trips away.
        const bool hasPrevious = start > 0 && !tableAtPosition(doc, start - 1);
        QTextBlock prevBlock = hasPrevious ? doc->findBlock(start - 1) : QTextBlock();
        if (prevBlock.isValid()) {
            const QTextBlockFormat prevFmt = prevBlock.blockFormat();
            const QTextCharFormat prevChar = prevBlock.charFormat();
            QTextCursor del(doc);
            del.setPosition(start - 1);
            del.setPosition(start + block.text().length(), QTextCursor::KeepAnchor);
            del.removeSelectedText();
            removed = block.text().length() + 1;
            del.setBlockFormat(prevFmt); // the merge may invalidate prevBlock
            del.setBlockCharFormat(prevChar);
        } else {
            QTextCursor del(doc);
            del.setPosition(start);
            del.setPosition(start + block.text().length(), QTextCursor::KeepAnchor);
            del.removeSelectedText();
            removed = block.text().length();
            QTextBlockFormat plain = fmt;
            plain.setProperty(PropBlockKind, KindParagraph);
            plain.setProperty(PropBlockPath, QStringList());
            plain.setProperty(PropBlockRawText, QString());
            plain.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
            QTextCursor bc(block);
            bc.setBlockFormat(plain);
        }
    }

    if (!itemTok.isEmpty()) {
        // Promote the item's remaining content when its last direct block
        // is gone: without one, the reverse mapping would keep the item as
        // a pure container (serializing as "- - child").
        const QStringList itemPath = path.mid(0, d + 1);
        const QList<Node> nodes = documentNodes(doc);
        bool hasDirect = false;
        for (const Node &n : nodes) {
            if (n.path == itemPath) {
                hasDirect = true;
                break;
            }
        }
        if (!hasDirect) {
            for (const Node &n : nodes) {
                if (n.path.size() <= itemPath.size() || !pathStartsWith(n.path, itemPath))
                    continue;
                QStringList newPath = n.path;
                newPath.removeAt(d);
                if (n.block.isValid()) {
                    QTextBlockFormat f = n.block.blockFormat();
                    f.setProperty(PropBlockPath, newPath);
                    QTextCursor c(n.block);
                    c.setBlockFormat(f);
                } else if (n.table) {
                    setTableCellPaths(n.table, newPath);
                }
            }
        }
        affected.insert(listIdOfToken(itemTok));
    }
    return removed;
}

// Join `right` into `left`: the survivor's style wins, the right block's
// marker prefix is dropped, and the caret lands at the join point.
void joinIntoLeft(QTextEdit *editor, const QTextBlock &left, const QTextBlock &right,
                  QSet<int> &affected)
{
    QTextDocument *doc = editor->document();
    const QTextCharFormat base = joinBaseFormat(left);

    QList<QPair<QString, QTextCharFormat>> frags;
    bool skippedPrefix = false;
    for (auto it = right.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid() || f.text().isEmpty())
            continue;
        if (!skippedPrefix && f.charFormat().boolProperty(PropInlinePrefix)) {
            skippedPrefix = true;
            continue;
        }
        frags.push_back({f.text(), rebasedFormat(f.charFormat(), base)});
    }

    const int joinPos = left.position() + left.text().length();
    eliminateBlock(doc, right, affected); // right follows left: left stays valid

    QTextCursor ins(doc);
    ins.setPosition(joinPos);
    for (const auto &f : frags)
        ins.insertText(f.first, f.second);

    QTextCursor c(doc);
    c.setPosition(joinPos);
    editor->setTextCursor(c);
}

// Backspace in a list item's marker zone at the top of the list (or with a
// non-list parent): the item leaves the list, keeping any quote ancestry,
// and its children are promoted one level.
void exitListItem(QTextEdit *editor, const QTextBlock &block, int d, QSet<int> &affected)
{
    QTextDocument *doc = editor->document();
    const QStringList path = block.blockFormat().property(PropBlockPath).toStringList();
    const QString itemTok = path[d];
    const QStringList itemPath = path.mid(0, d + 1);
    affected.insert(listIdOfToken(itemTok));

    const QList<Node> nodes = documentNodes(doc);
    QList<int> subtree;
    for (int i = 0; i < nodes.size(); ++i)
        if (pathStartsWith(nodes[i].path, itemPath))
            subtree.push_back(i);

    // Remove the marker prefix from the item's first direct block.
    QTextBlock firstDirect;
    for (int i : subtree) {
        const Node &n = nodes[i];
        if (!n.block.isValid() || n.path != itemPath)
            continue;
        firstDirect = n.block;
        auto it = n.block.begin();
        if (!it.atEnd()) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && f.charFormat().boolProperty(PropInlinePrefix)) {
                QTextCursor del(doc);
                del.setPosition(f.position());
                del.setPosition(f.position() + f.length(), QTextCursor::KeepAnchor);
                del.removeSelectedText();
            }
        }
        break;
    }

    // Re-tokenize the subtree: direct blocks drop the item token and take
    // their new ancestry's format; deeper blocks are promoted one level.
    for (int i : subtree) {
        const Node &n = nodes[i];
        QStringList newPath = n.path;
        newPath.removeAt(d);
        const bool direct = (n.path.size() == d + 1);
        if (n.block.isValid()) {
            QTextBlockFormat f = n.block.blockFormat();
            f.setProperty(PropBlockPath, newPath);
            if (direct) {
                const QString innermost = newPath.isEmpty() ? QString() : newPath.last();
                int markerKind = MarkerNone;
                int groupKind = GroupNone;
                int groupId = 0;
                if (innermost.startsWith(QLatin1String("i:"))) {
                    markerKind = markerKindOfToken(innermost);
                    groupKind = tokenParts(innermost).value(6) == QLatin1String("1")
                                    ? GroupListLoose
                                    : GroupListTight;
                    groupId = listIdOfToken(innermost);
                } else if (innermost.startsWith(QLatin1String("q:"))) {
                    groupKind = GroupQuote;
                    groupId = tokenParts(innermost).value(1).toInt();
                }
                f.setProperty(PropBlockMarkerKind, markerKind);
                f.setProperty(PropBlockGroupKind, groupKind);
                f.setProperty(PropBlockGroupId, groupId);
            }
            QTextCursor c(n.block);
            c.setBlockFormat(f);
        } else if (n.table) {
            setTableCellPaths(n.table, newPath);
        }
    }

    if (firstDirect.isValid()) {
        QTextCursor c(doc);
        c.setPosition(firstDirect.position());
        editor->setTextCursor(c);
    }

    // Numbered lists: the run following the exited item continues at the
    // exited item's number (macOS renumberOrderedLists
    // continuingAcrossBodyAt). The serializer derives numbers from each
    // token's start part plus position, so the following run's tokens take
    // the exited item's number as their start.
    const QStringList xp = tokenParts(itemTok);
    if (xp.value(3) == QLatin1String("1") && !subtree.isEmpty()) {
        const int xListId = listIdOfToken(itemTok);
        const int tokenStart = xp.value(5).toInt();
        // The exited item's ordinal within its contiguous run.
        int ordinal = 0;
        QStringList seen;
        for (int i = subtree.first() - 1; i >= 0; --i) {
            const QStringList &p = nodes[i].path;
            if (p.size() <= d || !p[d].startsWith(QLatin1String("i:"))
                || listIdOfToken(p[d]) != xListId)
                break;
            if (!seen.contains(p[d])) {
                seen.push_back(p[d]);
                ++ordinal;
            }
        }
        const int exitedNumber = tokenStart + ordinal;
        // The immediate following run of the same list.
        int runEnd = subtree.last();
        bool hasFollowing = false;
        for (int i = subtree.last() + 1; i < nodes.size(); ++i) {
            const QStringList &p = nodes[i].path;
            if (p.size() <= d || !p[d].startsWith(QLatin1String("i:"))
                || listIdOfToken(p[d]) != xListId)
                break;
            hasFollowing = true;
            runEnd = i;
        }
        if (hasFollowing) {
            for (int i = subtree.last() + 1; i <= runEnd; ++i) {
                QStringList newPath = nodes[i].path;
                QStringList parts = tokenParts(newPath[d]);
                if (parts.value(5).toInt() == exitedNumber)
                    continue;
                parts[5] = QString::number(exitedNumber);
                newPath[d] = parts.join(QLatin1Char(':'));
                setNodePath(nodes[i], newPath);
            }
        }
    }
}

// Backspace at the start of a code/html run: the whole run converts to
// body paragraphs, keeping list/quote ancestry (macOS BlockBoundaryTests).
void convertCodeRunToBody(QTextEdit *editor, const QTextBlock &firstLine, int rawId, int kind)
{
    for (QTextBlock b = firstLine; b.isValid(); b = b.next()) {
        const QTextBlockFormat f = b.blockFormat();
        if (f.intProperty(PropBlockRawId) != rawId || f.intProperty(PropBlockKind) != kind)
            break;
        QTextBlockFormat nf = f;
        nf.setProperty(PropBlockKind, KindParagraph);
        nf.setProperty(PropBlockRawId, 0);
        nf.setProperty(PropBlockFence, QString());
        nf.setProperty(PropBlockInfo, QString());
        QTextCursor bc(b);
        bc.setBlockFormat(nf);
        QTextCharFormat bodyFmt;
        bodyFmt.setFont(md::RenderStyle::of(editor->document()).body);
        bodyFmt.setFontWeight(QFont::Normal);
        QTextCursor sel(b);
        sel.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        sel.mergeCharFormat(bodyFmt);
    }
}

// Backspace at the start of a quote run: the line drops one quote level.
void exitQuoteLevel(const QTextBlock &block)
{
    const QTextBlockFormat f = block.blockFormat();
    QStringList path = f.property(PropBlockPath).toStringList();
    int qi = -1;
    for (int i = path.size() - 1; i >= 0; --i) {
        if (path[i].startsWith(QLatin1String("q:"))) {
            qi = i;
            break;
        }
    }
    if (qi < 0)
        return;
    path.removeAt(qi);
    QTextBlockFormat nf = f;
    nf.setProperty(PropBlockPath, path);
    int quoteDepth = 0;
    for (const QString &t : path)
        if (t.startsWith(QLatin1String("q:")))
            ++quoteDepth;
    if (quoteDepth == 0) {
        if (nf.intProperty(PropBlockGroupKind) == GroupQuote) {
            nf.setProperty(PropBlockGroupKind, GroupNone);
            nf.setProperty(PropBlockGroupId, 0);
        }
    }
    QTextCursor c(block);
    c.setBlockFormat(nf);
}

// Delete a divider block whole. A last-block divider is cleared to a plain
// empty paragraph instead (position + length is not a valid cursor
// position there); an empty paragraph round-trips away.
void deleteDividerBlock(QTextDocument *doc, const QTextBlock &divider)
{
    const int start = divider.position();
    const int end = start + divider.length();
    if (end < doc->characterCount() && !tableAtPosition(doc, end)) {
        QTextCursor del(doc);
        del.setPosition(start);
        del.setPosition(end, QTextCursor::KeepAnchor);
        del.removeSelectedText();
        return;
    }
    // Last block, or right before a table: merge into the previous block via the preceding
    // separator (same approach as eliminateBlock); without text
    // before it the block can only be cleared in place.
    QTextBlock prevBlock = start > 0 && !tableAtPosition(doc, start - 1) ? doc->findBlock(start - 1) : QTextBlock();
    if (prevBlock.isValid()) {
        const QTextBlockFormat prevFmt = prevBlock.blockFormat();
        QTextCursor del(doc);
        del.setPosition(start - 1);
        del.setPosition(start + divider.text().length(), QTextCursor::KeepAnchor);
        del.removeSelectedText();
        del.setBlockFormat(prevFmt); // the merge may invalidate prevBlock
        return;
    }
    QTextCursor del(doc);
    del.setPosition(start);
    del.setPosition(start + divider.text().length(), QTextCursor::KeepAnchor);
    del.removeSelectedText();
    QTextBlockFormat plain = divider.blockFormat();
    plain.setProperty(PropBlockKind, KindParagraph);
    plain.setProperty(PropBlockPath, QStringList());
    plain.setProperty(PropBlockRawText, QString());
    plain.clearProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
    QTextCursor bc(divider);
    bc.setBlockFormat(plain);
}

} // namespace

// Selection deletion normalization (macOS deleteSelectedText): selections
// inside a list marker zone behave like caret backspace in the zone,
// divider selections delete the divider whole, and selections ending
// exactly at a protected block's start keep the block boundary instead of
// merging into it. Other selections fall through to default behavior.
bool handleSelectionDelete(QTextEdit *editor, bool forward)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();
    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();
    if (end <= start)
        return false;

    QSet<int> affected;
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    const auto finish = [&](bool handled) {
        for (int listId : affected)
            rewriteListPrefixes(doc, listId);
        edit.endEditBlock();
        return handled;
    };

    const QTextBlock startBlock = doc->findBlock(start);
    if (!startBlock.isValid())
        return finish(false);
    const QTextBlockFormat fmt = startBlock.blockFormat();
    const int kind = fmt.intProperty(PropBlockKind);
    const int groupKind = fmt.intProperty(PropBlockGroupKind);
    const QStringList path = fmt.property(PropBlockPath).toStringList();

    // Marker zone: same normalization as caret backspace in the zone.
    const bool inList = (groupKind == GroupListTight || groupKind == GroupListLoose);
    if (inList && (kind == KindParagraph || kind == KindHeading)
        && end <= startBlock.position() + prefixLength(startBlock)) {
        const int d = lastItemDepth(path);
        if (d >= 0) {
            if (!outdentItem(editor, path[d], affected))
                exitListItem(editor, startBlock, d, affected);
            return finish(true);
        }
    }

    // Divider selection: delete the divider whole.
    if (kind == KindDivider && end <= startBlock.position() + startBlock.length()) {
        deleteDividerBlock(doc, startBlock);
        QTextCursor c(doc);
        c.setPosition(qMax(0, start - 1));
        editor->setTextCursor(c);
        return finish(true);
    }

    // Selection ending exactly at a protected block's start: delete the
    // text but keep the boundary by dropping the final separator from the
    // range (macOS commitStructuralEdit with the left terminator).
    // Note: tables are frames, and Qt selections are frame-atomic — a
    // selection can never end exactly at a table's first position, so only
    // regular protected blocks (divider, frontmatter) are checked here.
    bool protectedEnd = false;
    const QTextBlock endBlock = doc->findBlock(end);
    if (endBlock.isValid() && end == endBlock.position()) {
        const int endKind = endBlock.blockFormat().intProperty(PropBlockKind);
        protectedEnd = (endKind == KindDivider || endKind == KindFrontmatter);
    }
    if (protectedEnd && end - 1 > start) {
        QTextCursor del(doc);
        del.setPosition(start);
        del.setPosition(end - 1, QTextCursor::KeepAnchor);
        del.removeSelectedText();
        QTextCursor c(doc);
        c.setPosition(start);
        editor->setTextCursor(c);
        return finish(true);
    }
    return finish(false);
}


bool handleBoundaryBackspace(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    if (cursor.hasSelection())
        return handleSelectionDelete(editor, false);
    QTextDocument *doc = editor->document();
    const QTextBlock block = cursor.block();
    if (!block.isValid())
        return false;
    const int p = cursor.position();

    // An empty line below a table goes away; the caret steps into the table.
    // A line with text stays, and only the caret moves (see below).
    if (p == block.position() && isBlankLine(block) && !cursor.currentTable()) {
        QTextTable *above = tableAtPosition(doc, p - 1);
        QTextTable *below = tableAtPosition(doc, p + 1);
        if (above || (below && p == 0)) {
            cursor.beginEditBlock();
            if (below)
                setLineOpen(block, false);
            else if (block.next().isValid()) {
                cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
            }
            cursor.endEditBlock();
            editor->setTextCursor(above ? above->lastCursorPosition() : below->firstCursorPosition());
            return true;
        }
    }

    // Table cell boundary: step the caret back one position instead of
    // merging cells (macOS deleteBackward).
    if (p == block.position() && qobject_cast<QTextTable *>(cursor.currentFrame())) {
        QTextCursor c(doc);
        c.setPosition(qMax(0, p - 1));
        editor->setTextCursor(c);
        return true;
    }

    const QTextBlockFormat fmt = block.blockFormat();
    const int kind = fmt.intProperty(PropBlockKind);
    const int groupKind = fmt.intProperty(PropBlockGroupKind);
    const QStringList path = fmt.property(PropBlockPath).toStringList();

    QSet<int> affected;
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    // Every exit runs the prefix rewrites INSIDE the edit block so one
    // user action is one undo step (R3).
    const auto finish = [&](bool handled) {
        for (int listId : affected)
            rewriteListPrefixes(doc, listId);
        edit.endEditBlock();
        return handled;
    };

    // List item marker zone (before or right after the prefix): outdent one
    // level, or exit the list at the top. Never a raw character delete.
    const bool inList = (groupKind == GroupListTight || groupKind == GroupListLoose);
    if (inList && (kind == KindParagraph || kind == KindHeading)
        && p <= block.position() + prefixLength(block)) {
        const int d = lastItemDepth(path);
        // A later paragraph of an item joins the text above it instead.
        const QTextBlock above = block.previous();
        const bool continues = prefixLength(block) == 0 && above.isValid()
            && above.blockFormat().property(PropBlockPath).toStringList().value(d) == path.value(d);
        if (d >= 0 && !continues) {
            if (!outdentItem(editor, path[d], affected))
                exitListItem(editor, block, d, affected);
            return finish(true);
        }
    }

    if (p != block.position())
        return finish(false); // mid-block: default behavior

    const QList<Node> nodes = documentNodes(doc);
    int index = -1;
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].block == block) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return finish(false); // inside a table cell off a block start: default
    const Node *prev = index > 0 ? &nodes[index - 1] : nullptr;

    // Caret inside a divider block: delete it, caret to the previous end.
    if (kind == KindDivider) {
        const int divPos = block.position();
        deleteDividerBlock(doc, block);
        QTextCursor c(doc);
        c.setPosition(qMax(0, divPos - 1));
        c.movePosition(QTextCursor::EndOfBlock);
        editor->setTextCursor(c);
        return finish(true);
    }
    // Frontmatter: within-run line joins are allowed; run starts and joins
    // with outside blocks stay protected.
    if (kind == KindFrontmatter) {
        const int rawId = fmt.intProperty(PropBlockRawId);
        const bool withinRun = prev && prev->block.isValid()
                               && prev->block.blockFormat().intProperty(PropBlockKind)
                                      == KindFrontmatter
                               && prev->block.blockFormat().intProperty(PropBlockRawId) == rawId;
        if (!withinRun)
            return finish(true);
        if (prev->block.text().isEmpty()) {
            const int blockPos = block.position();
            const int removed = eliminateBlock(doc, prev->block, affected);
            QTextCursor c(doc);
            c.setPosition(qMax(0, blockPos - removed));
            editor->setTextCursor(c);
        } else {
            joinIntoLeft(editor, prev->block, block, affected);
        }
        return finish(true);
    }
    // Code/html run start: convert the whole run to body paragraphs.
    if (kind == KindCodeBlock || kind == KindHtml) {
        const int rawId = fmt.intProperty(PropBlockRawId);
        const bool runStart = !prev || !prev->block.isValid()
                              || prev->block.blockFormat().intProperty(PropBlockRawId) != rawId
                              || prev->block.blockFormat().intProperty(PropBlockKind) != kind;
        if (runStart) {
            convertCodeRunToBody(editor, block, rawId, kind);
            return finish(true);
        }
    }
    // Quote run start (direct quote lines only): drop one quote level.
    if (groupKind == GroupQuote) {
        const QString qTok = lastQuoteToken(path);
        const bool runStart = !qTok.isEmpty()
                              && (!prev || !prev->block.isValid()
                                  || lastQuoteToken(prev->path) != qTok);
        if (runStart) {
            exitQuoteLevel(block);
            return finish(true);
        }
    }
    if (!prev) {
        // Nothing to join at the top of the document: a heading becomes text.
        if (kind != KindHeading)
            return finish(false);
        QTextBlockFormat plain = fmt;
        plain.setProperty(PropBlockKind, KindParagraph);
        plain.setProperty(PropBlockLevel, 0);
        QTextCursor(block).setBlockFormat(plain);
        return finish(true);
    }
    // Previous node is a divider: delete it whole.
    if (prev->block.isValid()
        && prev->block.blockFormat().intProperty(PropBlockKind) == KindDivider) {
        const int divPos = prev->block.position();
        deleteDividerBlock(doc, prev->block);
        QTextCursor c(doc);
        c.setPosition(divPos);
        editor->setTextCursor(c);
        return finish(true);
    }
    // Previous node is a table: step the caret into its last cell.
    if (prev->table) {
        editor->setTextCursor(prev->table->lastCursorPosition());
        return finish(true);
    }
    // Protected neighbor (frontmatter): swallow rather than corrupt.
    if (prev->block.isValid() && !isJoinable(prev->block))
        return finish(true);
    if (!prev->block.isValid() || !isJoinable(block))
        return finish(false);
    // Generic join. An empty left block is removed and this block keeps its
    // style; otherwise this block's content merges into the survivor.
    if (prev->block.text().isEmpty()) {
        const int blockPos = block.position();
        const int removed = eliminateBlock(doc, prev->block, affected);
        QTextCursor c(doc);
        c.setPosition(qMax(0, blockPos - removed));
        editor->setTextCursor(c);
    } else {
        joinIntoLeft(editor, prev->block, block, affected);
    }
    return finish(true);
}

bool handleBoundaryForwardDelete(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    if (cursor.hasSelection())
        return handleSelectionDelete(editor, true);
    QTextDocument *doc = editor->document();
    const QTextBlock block = cursor.block();
    if (!block.isValid())
        return false;
    const int p = cursor.position();
    if (p != block.position() + block.text().length())
        return false; // not at the block end: default behavior

    // Table cell boundary: step the caret forward one position.
    if (qobject_cast<QTextTable *>(cursor.currentFrame())) {
        QTextCursor c(doc);
        c.setPosition(qMin(p + 1, doc->characterCount() - 1));
        editor->setTextCursor(c);
        return true;
    }

    const QTextBlockFormat fmt = block.blockFormat();
    const int kind = fmt.intProperty(PropBlockKind);

    QSet<int> affected;
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    const auto finish = [&](bool handled) {
        for (int listId : affected)
            rewriteListPrefixes(doc, listId);
        edit.endEditBlock();
        return handled;
    };

    const QList<Node> nodes = documentNodes(doc);
    int index = -1;
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].block == block) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return finish(false); // inside a table cell off a block end: default
    const Node *next = index + 1 < nodes.size() ? &nodes[index + 1] : nullptr;

    // Caret inside a divider block: delete it.
    if (kind == KindDivider) {
        deleteDividerBlock(doc, block);
        return finish(true);
    }
    // Frontmatter: within-run line joins only.
    if (kind == KindFrontmatter) {
        const int rawId = fmt.intProperty(PropBlockRawId);
        const bool withinRun = next && next->block.isValid()
                               && next->block.blockFormat().intProperty(PropBlockKind)
                                      == KindFrontmatter
                               && next->block.blockFormat().intProperty(PropBlockRawId) == rawId;
        if (!withinRun)
            return finish(true);
        if (block.text().isEmpty()) {
            const int removed = eliminateBlock(doc, block, affected);
            QTextCursor c(doc);
            c.setPosition(qMax(0, p - removed));
            editor->setTextCursor(c);
        } else {
            joinIntoLeft(editor, block, next->block, affected);
        }
        return finish(true);
    }
    if (!next)
        return finish(false); // last block: default behavior
    // Next node is a divider: delete it whole; the caret stays.
    if (next->block.isValid()
        && next->block.blockFormat().intProperty(PropBlockKind) == KindDivider) {
        deleteDividerBlock(doc, next->block);
        return finish(true);
    }
    // Next node is a table: step the caret into its first cell. An empty line
    // above the table goes away.
    if (next->table) {
        if (isBlankLine(block)) {
            if (index == 0 || nodes[index - 1].table) {
                setLineOpen(block, false);
            } else {
                QTextCursor del(doc);
                del.setPosition(p - 1);
                del.setPosition(p, QTextCursor::KeepAnchor);
                del.removeSelectedText();
            }
        }
        editor->setTextCursor(next->table->firstCursorPosition());
        return finish(true);
    }
    if (!next->block.isValid())
        return finish(false);
    // Protected neighbor (frontmatter): swallow rather than corrupt.
    if (!isJoinable(next->block) || !isJoinable(block))
        return finish(true);
    // Empty current block: remove it, the next block keeps its style.
    if (block.text().isEmpty()) {
        const int removed = eliminateBlock(doc, block, affected);
        QTextCursor c(doc);
        c.setPosition(qMax(0, p - removed));
        editor->setTextCursor(c);
        return finish(true);
    }
    // Generic join: this block survives.
    joinIntoLeft(editor, block, next->block, affected);
    return finish(true);
}

namespace {

QString newItemToken(const QString &tok)
{
    QStringList parts = tokenParts(tok);
    parts[2] = QString::number(md::nextGroupId());
    if (parts.value(7) == QLatin1String("2"))
        parts[7] = QStringLiteral("1"); // a new task is open
    return parts.join(QLatin1Char(':'));
}

// Moves `block` and the rest of its item into a new item of the same list.
void startItemAt(QTextDocument *doc, const QTextBlock &block, int depth)
{
    const QString old = block.blockFormat().property(PropBlockPath).toStringList().value(depth);
    const QString fresh = newItemToken(old);
    bool reached = false;
    for (const Node &n : documentNodes(doc)) {
        reached = reached || n.block == block;
        if (!reached)
            continue;
        if (n.path.value(depth) != old)
            break;
        QStringList path = n.path;
        path[depth] = fresh;
        setNodePath(n, path);
    }
}

} // namespace

bool handleEnterKey(QTextEdit *editor)
{
    QTextDocument *doc = editor->document();
    QTextCursor cursor = editor->textCursor();
    const QTextBlock block = cursor.block();
    const QTextBlockFormat format = block.blockFormat();
    const int kind = format.intProperty(PropBlockKind);
    QStringList path = format.property(PropBlockPath).toStringList();
    QTextBlockFormat body = format;
    body.setProperty(PropBlockKind, KindParagraph);
    body.clearProperty(PropBlockLevel);
    body.clearProperty(md::BlockSetext);
    body.clearProperty(PropBlockRawId);
    body.clearProperty(PropBlockFence);
    body.clearProperty(PropBlockInfo);

    if (kind == KindCodeBlock || kind == KindHtml || kind == KindFrontmatter) {
        const auto inRun = [&](const QTextBlock &b) {
            return b.isValid() && b.blockFormat().intProperty(PropBlockKind) == kind
                && b.blockFormat().intProperty(PropBlockRawId) == format.intProperty(PropBlockRawId);
        };
        const QTextBlock above = block.previous();
        if (kind == KindHtml && cursor.atBlockStart() && !block.text().isEmpty() && !inRun(above)) {
            // Nor can one open it: the line goes above.
            cursor.beginEditBlock();
            cursor.insertBlock();
            QTextCursor line(cursor.block().previous());
            line.setBlockFormat(body);
            line.setBlockCharFormat(QTextCharFormat());
            cursor.endEditBlock();
            editor->setTextCursor(cursor);
            return true;
        }
        if (kind == KindHtml && block.text().isEmpty() && inRun(above) && !inRun(block.next())) {
            // A blank line already ends HTML.
            cursor.setBlockFormat(body);
            cursor.setBlockCharFormat(QTextCharFormat());
            editor->setTextCursor(cursor);
            return true;
        }
        if (!block.text().isEmpty())
            return false;
        if (inRun(block.next()) || !inRun(above) || !above.text().isEmpty()
            || !inRun(above.previous())) {
            // Qt would only reset the format of an empty line.
            cursor.insertBlock();
            editor->setTextCursor(cursor);
            return true;
        }
        // Enter on the second blank line at the end leaves the code.
        cursor.beginEditBlock();
        QTextCursor del(above);
        del.setPosition(block.position(), QTextCursor::KeepAnchor);
        del.removeSelectedText();
        cursor.setBlockFormat(body);
        cursor.setBlockCharFormat(QTextCharFormat());
        cursor.endEditBlock();
        editor->setTextCursor(cursor);
        return true;
    }

    const int prefix = prefixLength(block);
    const bool inItem = !path.isEmpty() && path.last().startsWith(QLatin1String("i:"));
    const int depth = path.size() - 1;
    const auto finish = [&] {
        cursor.endEditBlock();
        editor->setTextCursor(cursor);
        return true;
    };

    if (block.text().length() <= prefix) {
        if (path.isEmpty() && kind == KindParagraph) {
            // Qt would only reset the format of a line that carries one.
            cursor.insertBlock();
            editor->setTextCursor(cursor);
            return true;
        }
        if (path.isEmpty() && kind != KindHeading)
            return false;
        // Enter on an empty line steps out of one thing: the heading style,
        // the item, or the quote.
        cursor.beginEditBlock();
        if (kind == KindHeading) {
            cursor.setBlockFormat(body);
        } else if (inItem && prefix == 0) {
            startItemAt(doc, block, depth);
        } else if (inItem) {
            QSet<int> affected;
            const QString item = path.last();
            if (!outdentItem(editor, item, affected))
                exitListItem(editor, block, depth, affected);
            for (int listId : affected)
                rewriteListPrefixes(doc, listId);
            cursor.endEditBlock();
            return true;
        } else {
            path.removeLast();
            body.setProperty(PropBlockPath, path);
            cursor.setBlockFormat(body);
        }
        return finish();
    }

    if (path.isEmpty() && kind != KindHeading)
        return false;

    cursor.beginEditBlock();
    if (cursor.positionInBlock() <= prefix) {
        if (inItem && prefix == 0) {
            startItemAt(doc, block, depth);
            return finish();
        }
        // At the start of the text a line opens above; the text stays as it is.
        if (inItem)
            path.last() = newItemToken(path.last());
        body.setProperty(PropBlockPath, path);
        cursor.setPosition(block.position());
        cursor.insertBlock();
        QTextCursor above(cursor.block().previous());
        above.setBlockFormat(body);
        cursor.setPosition(cursor.block().position() + prefixLength(cursor.block()));
        return finish();
    }
    // A heading is followed by text; split inside, both parts are headings.
    const bool atEnd = cursor.atBlockEnd();
    cursor.insertBlock();
    if (kind == KindHeading && atEnd) {
        cursor.setBlockFormat(body);
        cursor.setBlockCharFormat(QTextCharFormat());
    }
    if (inItem)
        startItemAt(doc, cursor.block(), depth);
    return finish();
}

bool openLineAtEdge(QTextEdit *editor, bool above)
{
    QTextCursor cursor = editor->textCursor();
    if (cursor.hasSelection())
        return false;
    QTextDocument *doc = editor->document();
    QTextBlockFormat plain;
    plain.setProperty(PropBlockKind, KindParagraph);
    plain.setProperty(PropBlockPath, QStringList());

    if (const QTextTable *table = cursor.currentTable()) {
        const QTextBlock first = doc->firstBlock();
        if (!above || table->cellAt(cursor).row() != 0 || table->firstPosition() != 1
            || !md::DocumentLayout::takesNoSpace(first))
            return false;
        setLineOpen(first, true);
        editor->setTextCursor(QTextCursor(first));
        return true;
    }
    const QTextBlock block = cursor.block();
    const int kind = block.blockFormat().intProperty(PropBlockKind);
    if (kind != KindDivider && kind != KindCodeBlock && kind != KindHtml
        && (kind != KindFrontmatter || above))
        return false;
    if (above ? block.previous().isValid() : block.next().isValid())
        return false;
    const QTextLayout *lines = block.layout();
    const QTextLine line = lines->lineForTextPosition(cursor.positionInBlock());
    if (line.isValid() && line.lineNumber() != (above ? 0 : lines->lineCount() - 1))
        return false;
    cursor.beginEditBlock();
    if (above) {
        cursor.movePosition(QTextCursor::Start);
        cursor.insertBlock(block.blockFormat(), block.charFormat());
        cursor.movePosition(QTextCursor::Start);
        cursor.setBlockFormat(plain);
        cursor.setBlockCharFormat(QTextCharFormat());
    } else {
        cursor.movePosition(QTextCursor::End);
        cursor.insertBlock(plain, QTextCharFormat());
    }
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    return true;
}

ConformScope::ConformScope(QTextEdit *editor)
    : m_editor(editor), m_document(editor->document()), m_revision(editor->document()->revision())
{
    m_connection = QObject::connect(m_document, &QTextDocument::contentsChange,
                                    [this](int from, int, int added) {
        m_from = m_from < 0 ? from : qMin(m_from, from);
        m_to = qMax(m_to, from + added);
    });
}

ConformScope::~ConformScope()
{
    QObject::disconnect(m_connection);
    if (!m_document || m_from < 0 || m_document->revision() == m_revision)
        return;
    const md::RenderStyle style = md::RenderStyle::of(m_document);
    QTextCursor wrap(m_document);
    wrap.joinPreviousEditBlock();
    md::conformRange(m_document, style, m_from, m_to);
    // Emptying the only line between two tables must not hide it.
    if (m_editor && md::DocumentLayout::takesNoSpace(m_editor->textCursor().block()))
        setLineOpen(m_editor->textCursor().block(), true);
    wrap.endEditBlock();
    if (m_editor)
        clearMarkerTypingFormat(m_editor);
}

void clearMarkerTypingFormat(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    if (cursor.hasSelection())
        return; // the format would go to the selected text
    QTextCharFormat format = cursor.charFormat();
    if (format.boolProperty(PropInlinePrefix)) {
        format = cursor.blockCharFormat();
        format.setProperty(PropInlinePrefix, false);
        format.setProperty(PropInlineTokens, QStringList());
    } else {
        // Line breaks and images are single objects; text after one is text.
        QStringList tokens = format.property(PropInlineTokens).toStringList();
        if (tokens.isEmpty() || !(tokens.last() == QLatin1String("soft")
                                  || tokens.last().startsWith(QLatin1String("hard:"))
                                  || tokens.last().startsWith(QLatin1String("img:"))))
            return;
        QTextCursor next(cursor);
        if (!cursor.atBlockEnd() && next.movePosition(QTextCursor::NextCharacter)
            && next.charFormat().property(PropInlineTokens).toStringList() == tokens)
            return;
        tokens.removeLast();
        format.setProperty(PropInlineTokens, tokens);
    }
    cursor.setCharFormat(format);
    editor->setTextCursor(cursor);
}

bool deleteBlockSpan(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    QTextDocument *doc = editor->document();
    int start = cursor.selectionStart();
    int end = cursor.selectionEnd();
    const QTextBlock first = doc->findBlock(start);
    const QTextBlock last = doc->findBlock(end);
    if (!cursor.hasSelection() || first == last || tableAtPosition(doc, start)
        || tableAtPosition(doc, end))
        return false;
    for (const QTextFrame *frame : doc->rootFrame()->childFrames())
        if (frame->firstPosition() > start && frame->lastPosition() < end)
            return false; // a whole table is inside: default removal
    const bool fromStart = start <= first.position() + prefixLength(first);
    const auto isDivider = [](const QTextBlock &b) {
        return b.blockFormat().intProperty(PropBlockKind) == KindDivider;
    };
    QTextBlockFormat keep = first.blockFormat();
    if ((fromStart && !isDivider(last)) || isDivider(first))
        keep = last.blockFormat();
    if (fromStart)
        start = first.position();
    // A selection ending where a divider starts leaves the divider alone.
    if (isDivider(last) && !isDivider(first) && end == last.position())
        --end;
    else
        end = qMax(end, last.position() + prefixLength(last));

    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    const bool joinsCode = first.blockFormat().intProperty(PropBlockKind) != KindCodeBlock
        && last.blockFormat().intProperty(PropBlockKind) == KindCodeBlock;
    cursor.removeSelectedText();
    // Code indentation means nothing once the line is part of a paragraph.
    while (joinsCode && cursor.block().text().mid(cursor.positionInBlock()).startsWith(QLatin1Char(' ')))
        cursor.deleteChar();
    cursor.setBlockFormat(keep);
    cursor.setPosition(qMax(cursor.position(), cursor.block().position() + prefixLength(cursor.block())));
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    return true;
}

namespace {

// The table's container path, read from its first cell (the serializer reads
// it from cell (0,0) too, so this is the authoritative copy).
QStringList tablePath(const QTextTable *table)
{
    return table->cellAt(0, 0).firstCursorPosition().block().blockFormat()
        .property(PropBlockPath).toStringList();
}

// Puts the caret on an empty line right below the table, inside the quotes and
// items of `path`.
void stepBelowTable(QTextEdit *editor, const QTextTable *table, const QStringList &path)
{
    const QTextBlock after = editor->document()->findBlock(table->lastPosition() + 1);
    QTextBlockFormat line;
    line.setProperty(PropBlockKind, KindParagraph);
    line.setProperty(PropBlockPath, path);
    QTextCursor cursor = editor->textCursor();
    cursor.beginEditBlock();
    cursor.setPosition(after.position());
    const bool reuse = isBlankLine(after);
    if (!reuse) {
        cursor.insertBlock(cursor.blockFormat(), cursor.blockCharFormat());
        cursor.movePosition(QTextCursor::PreviousBlock);
    }
    if (!reuse || !path.isEmpty())
        cursor.setBlockFormat(line);
    if (md::DocumentLayout::takesNoSpace(cursor.block()))
        setLineOpen(cursor.block(), true);
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

} // namespace

bool exitContainer(QTextEdit *editor)
{
    QTextDocument *doc = editor->document();
    QTextCursor cursor = editor->textCursor();
    QTextBlockFormat plain;
    plain.setProperty(PropBlockKind, KindParagraph);
    plain.setProperty(PropBlockPath, QStringList());

    int row = 0, column = 0;
    if (QTextTable *table = tableAtCursor(editor, &row, &column)) {
        if (row != table->rows() - 1 || column != table->columns() - 1) {
            QApplication::beep();
            return true;
        }
        stepBelowTable(editor, table, tablePath(table));
        return true;
    }

    // The outermost container: the first path token, or the code run.
    const QTextBlock block = cursor.block();
    const QTextBlockFormat format = block.blockFormat();
    const QStringList path = format.property(PropBlockPath).toStringList();
    const int kind = format.intProperty(PropBlockKind);
    const bool code = kind == KindCodeBlock || kind == KindHtml || kind == KindFrontmatter;
    if (path.isEmpty() && !code)
        return false;
    const auto inside = [&](const QTextBlock &b) {
        const QTextBlockFormat f = b.blockFormat();
        const QStringList other = f.property(PropBlockPath).toStringList();
        if (path.isEmpty())
            return f.intProperty(PropBlockKind) == kind
                && f.intProperty(PropBlockRawId) == format.intProperty(PropBlockRawId)
                && other.isEmpty();
        if (other.isEmpty())
            return false;
        if (path.first().startsWith(QLatin1String("i:")))
            return other.first().section(QLatin1Char(':'), 1, 1)
                == path.first().section(QLatin1Char(':'), 1, 1);
        return other.first() == path.first();
    };
    QTextBlock last = block;
    while (last.next().isValid() && inside(last.next()))
        last = last.next();

    if (const QTextTable *table = tableAtPosition(doc, last.position())) {
        stepBelowTable(editor, table, {});
        return true;
    }
    if (isBlankLine(last.next())) {
        cursor.setPosition(last.next().position());
    } else {
        cursor.setPosition(last.position() + last.length() - 1);
        cursor.insertBlock(plain, QTextCharFormat());
    }
    editor->setTextCursor(cursor);
    return true;
}

void applyCommand(QTextEdit *editor, const QString &command, const TableCellRect *rect)
{
    if (!editor || editor->isReadOnly())
        return;
    std::optional<ConformScope> conform;
    if (command != QLatin1String("undo") && command != QLatin1String("redo"))
        conform.emplace(editor);

    // Over a cell rectangle: inline commands apply to every cell of the
    // rect; block commands and link are refused (macOS refuses block
    // content inside or across table cells — tableSelectionContext .
    // spansTable). Undo/redo stay wired.
    if (rect && rect->multiCell()) {
        if (command == QLatin1String("undo")) {
            editor->undo();
        } else if (command == QLatin1String("redo")) {
            editor->redo();
        } else if (command == QLatin1String("bold")) {
            toggleInline(editor, Token::strong, rect);
        } else if (command == QLatin1String("italic")) {
            toggleInline(editor, Token::emphasis, rect);
        } else if (command == QLatin1String("strike")) {
            toggleInline(editor, Token::strike, rect);
        } else if (command == QLatin1String("underline")) {
            toggleInline(editor, Token::underline, rect);
        } else if (command == QLatin1String("highlight")) {
            toggleInline(editor, Token::highlight, rect);
        } else if (command == QLatin1String("code")) {
            toggleInline(editor, Token::code, rect);
        }
        return;
    }

    const bool blockCommand = command == QLatin1String("codeblock")
        || command == QLatin1String("quote") || command == QLatin1String("divider")
        || command == QLatin1String("contents") || command == QLatin1String("table") || command.startsWith(QLatin1String("list-"))
        || command.startsWith(QLatin1String("heading:"));
    const QTextCursor selection = editor->textCursor();
    bool touchesTable = tableAtPosition(editor->document(), selection.selectionStart())
        || tableAtPosition(editor->document(), selection.selectionEnd());
    for (const QTextFrame *frame : editor->document()->rootFrame()->childFrames())
        touchesTable = touchesTable
            || (selection.hasSelection() && frame->firstPosition() > selection.selectionStart()
                && frame->firstPosition() <= selection.selectionEnd());
    if (blockCommand && touchesTable) {
        QApplication::beep();
        return;
    }

    if (command == QLatin1String("undo")) {
        editor->undo();
    } else if (command == QLatin1String("redo")) {
        editor->redo();
    } else if (command == QLatin1String("bold")) {
        toggleInline(editor, Token::strong);
    } else if (command == QLatin1String("italic")) {
        toggleInline(editor, Token::emphasis);
    } else if (command == QLatin1String("strike")) {
        toggleInline(editor, Token::strike);
    } else if (command == QLatin1String("underline")) {
        toggleInline(editor, Token::underline);
    } else if (command == QLatin1String("highlight")) {
        toggleInline(editor, Token::highlight);
    } else if (command == QLatin1String("code")) {
        toggleInline(editor, Token::code);
    } else if (command == QLatin1String("link")) {
        insertLink(editor);
    } else if (command == QLatin1String("codeblock")) {
        toggleCodeBlock(editor);
    } else if (command == QLatin1String("quote")) {
        toggleQuote(editor);
    } else if (command == QLatin1String("list-bullet")) {
        toggleList(editor, QStringLiteral("bullet"));
    } else if (command == QLatin1String("list-numbered")) {
        toggleList(editor, QStringLiteral("numbered"));
    } else if (command == QLatin1String("list-task")) {
        toggleList(editor, QStringLiteral("task"));
    } else if (command.startsWith(QLatin1String("heading:"))) {
        setHeadingLevel(editor, command.mid(8).toInt());
    } else if (command == QLatin1String("divider")) {
        insertDivider(editor);
    } else if (command == QLatin1String("table")) {
        insertTableWithDialog(editor);
    } else if (command == QLatin1String("contents")) {
        insertTableOfContents(editor);
    } else if (command == QLatin1String("indent")) {
        handleListTabKey(editor, false);
    } else if (command == QLatin1String("outdent")) {
        handleListTabKey(editor, true);
    }
}

void insertLink(QTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();

    bool ok = false;
    const QString url = QInputDialog::getText(
        editor, QObject::tr("Insert Link"), QObject::tr("URL:"), QLineEdit::Normal,
        QStringLiteral("https://"), &ok);
    if (!ok || url.isEmpty() || url == QLatin1String("https://"))
        return;

    const QString token = QStringLiteral("link:") + url + QChar(0x1f);
    const md::RenderStyle style = md::RenderStyle::of(editor->document());
    const QFont bodyFont = style.body;
    QFont monoFont = bodyFont;
    monoFont.setFamily(QStringLiteral("monospace"));
    const QColor codeBg(0, 0, 0, 20);
    const QColor linkColor(0x2a, 0x6f, 0xdb);

    cursor.beginEditBlock();

    if (!cursor.hasSelection()) {
        // No selection: insert the URL as the link text.
        QTextCharFormat fmt = textFormatAt(cursor);
        QStringList tokens = fmt.property(PropInlineTokens).toStringList();
        tokens.append(token);
        fmt.setProperty(PropInlineTokens, tokens);
        applyVisualFromTokens(fmt, tokens, bodyFont, monoFont, codeBg, linkColor, style.highlightBackground);
        cursor.insertText(url, fmt);
    } else {
        const int start = cursor.selectionStart();
        const int end = cursor.selectionEnd();
        QTextDocument *doc = editor->document();

        forEachFragment(doc, start, end, [&](QTextCharFormat &fmt) {
            QStringList tokens = fmt.property(PropInlineTokens).toStringList();
            // Remove any existing link token before adding the new one.
            tokens.erase(std::remove_if(tokens.begin(), tokens.end(),
                [](const QString &t) {
                    return t.startsWith(QLatin1String("link:"))
                        || t.startsWith(QLatin1String("auto:"));
                }),
                tokens.end());
            tokens.append(token);
            fmt.setProperty(PropInlineTokens, tokens);
            applyVisualFromTokens(fmt, tokens, bodyFont, monoFont, codeBg, linkColor, style.highlightBackground);
        });
    }

    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

namespace {

// True when the block carries no visible text (prefix fragments ignored).
bool blockIsEmpty(const QTextBlock &block)
{
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        if (!frag.isValid())
            continue;
        if (frag.charFormat().boolProperty(PropInlinePrefix))
            continue;
        if (!frag.text().trimmed().isEmpty())
            return false;
    }
    return true;
}

QTextBlockFormat dividerBlockFormat(const QStringList &path)
{
    QTextBlockFormat bf;
    bf.setProperty(PropBlockKind, KindDivider);
    bf.setProperty(PropBlockRawText, QStringLiteral("---"));
    bf.setProperty(PropBlockPath, path);
    return bf;
}

// Clean body typing format for the cursor after an insertion (macOS sets
// typingAttributes to defaultAttributes): no inline tokens, no prefix.
void setCleanTypingFormat(QTextCursor &cursor, const md::RenderStyle &style)
{
    QTextCharFormat fmt;
    fmt.setFont(style.body);
    fmt.setProperty(PropInlinePrefix, false);
    fmt.setProperty(PropInlineTokens, QStringList());
    cursor.setCharFormat(fmt);
}

} // namespace

namespace {

// Puts a block of its own at the caret, in the place of the selection or of an
// empty line, without blank lines around it. `fill` gets a cursor in it.
void insertOwnBlock(QTextEdit *editor, QTextBlockFormat (*formatFor)(const QStringList &path),
                    const std::function<void(QTextCursor)> &fill = {})
{
    if (!editor)
        return;
    QTextCursor cursor = editor->textCursor();
    if (qobject_cast<QTextTable *>(cursor.currentFrame()))
        return; // macOS refusesBlockCommandInTable

    QTextDocument *doc = editor->document();
    const md::RenderStyle style = md::RenderStyle::of(editor->document());

    cursor.beginEditBlock();
    if (cursor.hasSelection()) {
        if (!deleteBlockSpan(editor))
            cursor.removeSelectedText();
        else
            cursor = editor->textCursor();
    }

    const QTextBlock block = cursor.block();
    const int posInBlock = cursor.positionInBlock();
    const int textLen = block.length() - 1; // excl. paragraph separator
    const QStringList path = block.blockFormat().property(PropBlockPath).toStringList();
    // It ends a list but stays in the quote around it.
    const QStringList outer(path.begin(), std::find_if(path.begin(), path.end(),
        [](const QString &t) { return t.startsWith(QLatin1String("i:")); }));
    const QTextBlockFormat ownBf = formatFor(outer);
    QTextCursor own;
    const auto keep = [&] {
        own = cursor;
        own.setKeepPositionOnInsert(true); // where the next block is opened
    };
    QTextBlockFormat bodyBf;
    bodyBf.setProperty(PropBlockKind, KindParagraph);
    bodyBf.setProperty(PropBlockPath, outer);
    QTextCharFormat bodyCf;
    bodyCf.setFont(style.body);

    if (blockIsEmpty(block) && doc->blockCount() > 1) {
        // It replaces a blank line or empty list item.
        cursor.setPosition(block.position());
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        cursor.setBlockFormat(ownBf);
        keep();
        // Cursor after it: next block start, or a fresh body
        // block when this became the last one.
        if (block.next().isValid()) {
            cursor.movePosition(QTextCursor::NextBlock);
        } else {
            cursor.movePosition(QTextCursor::EndOfBlock);
            cursor.insertBlock();
            cursor.setBlockFormat(bodyBf);
        }
    } else if (posInBlock == 0
               && (block.position() == 0 || tableAtPosition(doc, block.position() - 1))) {
        // Document start or right after a table: split off an empty block and
        // use it (insertBlock moves the text into the second).
        cursor.insertBlock();
        cursor.movePosition(QTextCursor::PreviousBlock);
        cursor.setBlockFormat(ownBf);
        keep();
        cursor.movePosition(QTextCursor::NextBlock);
    } else if (posInBlock == 0) {
        // Before the current block: insert at the previous block's
        // end so no blank line is stranded above.
        cursor.movePosition(QTextCursor::PreviousBlock);
        cursor.movePosition(QTextCursor::EndOfBlock);
        cursor.insertBlock(ownBf, bodyCf);
        keep();
        cursor.movePosition(QTextCursor::NextBlock);
    } else if (posInBlock >= textLen) {
        // Cursor at the block's end (macOS steps past the paragraph break):
        // it goes after this block.
        cursor.movePosition(QTextCursor::EndOfBlock);
        cursor.insertBlock(ownBf, bodyCf);
        keep();
        if (cursor.block().next().isValid()) {
            cursor.movePosition(QTextCursor::NextBlock);
        } else {
            cursor.movePosition(QTextCursor::EndOfBlock);
            cursor.insertBlock();
            cursor.setBlockFormat(bodyBf);
        }
    } else {
        // Mid-paragraph: split around it.
        cursor.insertBlock(); // [before][after], cursor at after's start
        cursor.movePosition(QTextCursor::PreviousBlock);
        cursor.movePosition(QTextCursor::EndOfBlock);
        cursor.insertBlock(ownBf, bodyCf); // [before][own][after]
        keep();
        cursor.movePosition(QTextCursor::NextBlock);
    }

    if (fill)
        fill(own);
    setCleanTypingFormat(cursor, style);
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

QTextBlockFormat bodyBlockFormat(const QStringList &path)
{
    QTextBlockFormat format;
    format.setProperty(PropBlockKind, KindParagraph);
    format.setProperty(PropBlockPath, path);
    return format;
}

// A list item or code block isn't split for a block that can't be in it: the
// caret goes to its end.
void leaveItemOrCode(QTextEdit *editor)
{
    QTextCursor at = editor->textCursor();
    const QStringList path = at.blockFormat().property(PropBlockPath).toStringList();
    if (at.blockFormat().intProperty(PropBlockKind) == KindCodeBlock) {
        const int rawId = at.blockFormat().intProperty(PropBlockRawId);
        while (at.block().next().isValid()
               && at.block().next().blockFormat().intProperty(PropBlockRawId) == rawId)
            at.movePosition(QTextCursor::NextBlock);
        at.movePosition(QTextCursor::EndOfBlock);
        editor->setTextCursor(at);
    } else if (std::any_of(path.begin(), path.end(),
                           [](const QString &t) { return t.startsWith(QLatin1String("i:")); })) {
        at.movePosition(QTextCursor::EndOfBlock);
        editor->setTextCursor(at);
    }
}

} // namespace

void insertDivider(QTextEdit *editor)
{
    insertOwnBlock(editor, dividerBlockFormat);
}

bool acceptsBlocks(const QTextEdit *editor)
{
    if (editor->isReadOnly())
        return false;
    // Neither inside a table nor in place of one or a part of it.
    const QTextCursor cursor = editor->textCursor();
    QTextCursor start = cursor, end = cursor;
    start.setPosition(cursor.selectionStart());
    end.setPosition(cursor.selectionEnd());
    if (start.currentTable() || end.currentTable())
        return false;
    for (QTextBlock block = start.block(); cursor.hasSelection() && block.isValid()
         && block.position() < end.position(); block = block.next())
        if (QTextCursor(block).currentTable())
            return false;
    return true;
}

bool insertImages(QTextEdit *editor, const QList<md::ImageReference> &images)
{
    if (images.isEmpty() || !acceptsBlocks(editor))
        return false;
    const ConformScope conform(editor);
    QTextCursor step(editor->document());
    step.beginEditBlock();
    if (!editor->textCursor().hasSelection())
        leaveItemOrCode(editor);
    for (const md::ImageReference &image : images)
        insertOwnBlock(editor, bodyBlockFormat, [&](QTextCursor at) {
            QTextCharFormat format;
            format.setFont(md::RenderStyle::of(editor->document()).body);
            md::setImage(format, image);
            at.insertText(QString(QChar::ObjectReplacementCharacter), format);
        });
    step.endEditBlock();
    return true;
}

void changeLinks(QTextDocument *document,
                 const std::function<std::optional<QString>(const QString &)> &changed)
{
    QTextCursor cursor(document);
    cursor.joinPreviousEditBlock();
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        QList<std::tuple<int, int, QTextCharFormat>> links;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            QTextCharFormat format = it.fragment().charFormat();
            QStringList tokens = format.property(PropInlineTokens).toStringList();
            for (QString &token : tokens) {
                if (!token.startsWith(QLatin1String("link:")))
                    continue;
                const QString address = token.mid(5).section(QChar(0x1f), 0, 0);
                if (const auto other = changed(address)) {
                    token.replace(5, address.size(), *other);
                    format.setProperty(PropInlineTokens, tokens);
                    format.setAnchorHref(*other);
                    links.append({it.fragment().position(), it.fragment().length(), format});
                }
            }
        }
        for (const auto &[at, length, format] : std::as_const(links)) {
            cursor.setPosition(at);
            cursor.setPosition(at + length, QTextCursor::KeepAnchor);
            cursor.setCharFormat(format);
        }
    }
    cursor.endEditBlock();
}

void changeImage(QTextEdit *editor, int position, const md::ImageReference &image)
{
    QTextCursor cursor(editor->document());
    cursor.setPosition(position);
    cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
    QTextCharFormat format = cursor.charFormat();
    md::setImage(format, image);
    cursor.setCharFormat(format);
}

void removeImage(QTextEdit *editor, int position)
{
    const ConformScope conform(editor);
    QTextCursor cursor(editor->document());
    cursor.setPosition(position);
    const QTextBlock block = cursor.block(), next = block.next(), previous = block.previous();
    cursor.beginEditBlock();
    if (block.length() > 2 || cursor.currentTable()) {
        cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    } else if (previous.isValid() && !tableAtPosition(editor->document(), previous.position())) {
        // Its paragraph goes with it.
        const QTextBlockFormat format = previous.blockFormat();
        cursor.setPosition(previous.position() + previous.length() - 1);
        cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        cursor.setBlockFormat(format);
    } else if (!previous.isValid() && next.isValid() && !tableAtPosition(editor->document(), next.position())) {
        const QTextBlockFormat format = next.blockFormat();
        cursor.setPosition(next.position(), QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        cursor.setBlockFormat(format);
    } else {
        cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

void insertTable(QTextEdit *editor, int rows, int cols)
{
    if (!editor || rows < 1 || cols < 1)
        return;
    const ConformScope conform(editor);
    if (editor->textCursor().hasSelection()) {
        // The table goes after the selection; it never replaces text.
        QTextCursor end = editor->textCursor();
        end.setPosition(end.selectionEnd());
        editor->setTextCursor(end);
    }
    leaveItemOrCode(editor);
    QTextCursor cursor = editor->textCursor();
    if (qobject_cast<QTextTable *>(cursor.currentFrame()))
        return; // macOS refusesBlockCommandInTable

    const md::RenderStyle style = md::RenderStyle::of(editor->document());
    const QTextBlock block = cursor.block();
    const QStringList path = block.blockFormat().property(PropBlockPath).toStringList();

    cursor.beginEditBlock();
    if (cursor.hasSelection())
        cursor.removeSelectedText();

    // A cursor at a block's start would split the block and strand an empty
    // remnant above the table (Qt's split leaves the upper half behind; it
    // owns the frame anchor and cannot be deleted). macOS inserts the table
    // before the paragraph with no stranded line, so insert at the previous
    // block's end instead — same position (insertDivider does the same). At
    // document start, or right after another table, the remnant above is
    // unavoidable and left in place, as at render time. Both this move and
    // a cursor at a block's end split so that the after-part is empty: the
    // split strands an empty remnant BELOW the table, removed after the
    // insert (mid-document it owns no frame marker — verified empirically).
    bool strandedBelow = !blockIsEmpty(cursor.block())
        && cursor.positionInBlock() >= cursor.block().length() - 1;
    if (cursor.positionInBlock() == 0) {
        QTextCursor prev = cursor;
        prev.movePosition(QTextCursor::PreviousBlock);
        if (prev.block().isValid() && !qobject_cast<QTextTable *>(prev.currentFrame())) {
            prev.movePosition(QTextCursor::EndOfBlock);
            cursor = prev;
            strandedBelow = true;
        }
    }

    QTextTableFormat tf;
    tf.setCellSpacing(0);

    QTextTable *table = cursor.insertTable(rows, cols, tf);
    if (!table) {
        cursor.endEditBlock();
        return;
    }

    // Cell blocks mirror renderTable: paragraph kind, the current path
    // (so tables inserted inside quotes/lists round-trip into them), and
    // a bold header row.
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            QTextCursor cc = table->cellAt(r, c).firstCursorPosition();
            QTextBlockFormat bf;
            bf.setProperty(PropBlockKind, KindParagraph);
            bf.setProperty(PropBlockPath, path);
            bf.setProperty(PropBlockAlign, 0);
            cc.setBlockFormat(bf);
            QTextCharFormat cf;
            cf.setFont(style.body);
            if (r == 0)
                md::setBold(cf, true);
            cc.setBlockCharFormat(cf);
        }
    }

    if (strandedBelow) {
        QTextCursor below(editor->document());
        int afterPos = table->lastPosition() + 1;
        if (afterPos >= editor->document()->characterCount())
            afterPos = editor->document()->characterCount() - 1;
        below.setPosition(afterPos);
        const QTextBlock remnant = below.block();
        // A remnant in last position owns the frame's end marker and stays
        // (Qt always keeps a trailing block after a table), as at render time.
        const bool tableNext = remnant.next().isValid() && QTextCursor(remnant.next()).currentTable();
        if (tableNext && blockIsEmpty(remnant)) {
            // Removing it would take the next table along.
            QTextBlockFormat plain;
            plain.setProperty(PropBlockKind, KindParagraph);
            plain.setProperty(PropBlockPath, QStringList());
            QTextCursor(remnant).setBlockFormat(plain);
        } else if (remnant.isValid() && blockIsEmpty(remnant) && remnant.next().isValid()) {
            QTextCursor dc(remnant);
            dc.movePosition(QTextCursor::StartOfBlock);
            dc.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            dc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
            dc.removeSelectedText();
        }
    }

    // Cursor into the first cell (macOS places it at the table start).
    QTextCursor firstCell = table->cellAt(0, 0).firstCursorPosition();
    cursor.endEditBlock();
    editor->setTextCursor(firstCell);
}

void insertTableWithDialog(QTextEdit *editor)
{
    if (!editor)
        return;
    QDialog dialog(editor);
    dialog.setWindowTitle(QObject::tr("Insert Table"));
    auto *layout = new QFormLayout(&dialog);
    auto *rowsSpin = new QSpinBox(&dialog);
    rowsSpin->setRange(2, 20);
    rowsSpin->setValue(3);
    auto *colsSpin = new QSpinBox(&dialog);
    colsSpin->setRange(2, 10);
    colsSpin->setValue(3);
    layout->addRow(QObject::tr("Rows"), rowsSpin);
    layout->addRow(QObject::tr("Columns"), colsSpin);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                         &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    if (dialog.exec() == QDialog::Accepted)
        insertTable(editor, rowsSpin->value(), colsSpin->value());
}

// ------------------------------------------------------------ table editing

namespace {

// Places the caret at the start of a cell's content (macOS moveCaretToCell).
void setCursorToCell(QTextEdit *editor, QTextTable *table, int row, int col)
{
    editor->setTextCursor(table->cellAt(row, col).firstCursorPosition());
}

// Applies the renderer's per-cell block format to a cell: paragraph kind,
// the table's path, and the column alignment. `align` is the Block::Align
// value; new columns take Align::None like macOS, new rows take their
// column's alignment like a fresh render.
void formatCellBlock(QTextTable *table, int row, int col, const QStringList &path, int align)
{
    QTextCursor cc = table->cellAt(row, col).firstCursorPosition();
    QTextBlockFormat bf;
    bf.setProperty(PropBlockKind, KindParagraph);
    bf.setProperty(PropBlockPath, path);
    bf.setProperty(PropBlockAlign, align);
    bf.setAlignment(align == int(md::Block::Align::Center) ? Qt::AlignHCenter
                    : align == int(md::Block::Align::Right) ? Qt::AlignRight : Qt::AlignLeft);
    cc.setBlockFormat(bf);
    QTextCharFormat cf;
    cf.setFont(md::RenderStyle::of(table->document()).body);
    if (row == 0)
        md::setBold(cf, true);
    cc.setBlockCharFormat(cf);
}

// The column alignments, read from the header row like the serializer does.
QList<int> columnAligns(const QTextTable *table)
{
    QList<int> aligns;
    for (int c = 0; c < table->columns(); ++c)
        aligns.push_back(table->cellAt(0, c).firstCursorPosition().block().blockFormat()
                             .intProperty(PropBlockAlign));
    return aligns;
}

// Formats the cells of a freshly inserted row (insertRows/appendRows leave
// them with default formats and no path tokens).
void fixupNewRow(QTextTable *table, int row)
{
    const QStringList path = tablePath(table);
    const QList<int> aligns = columnAligns(table);
    for (int c = 0; c < table->columns(); ++c)
        formatCellBlock(table, row, c, path, c < aligns.size() ? aligns[c] : 0);
}

// Formats the cells of a freshly inserted column. The new column takes no
// alignment (macOS addTableColumnLeft/Right; it serializes as `---`).
void fixupNewColumn(QTextTable *table, int col)
{
    const QStringList path = tablePath(table);
    for (int r = 0; r < table->rows(); ++r)
        formatCellBlock(table, r, col, path, 0);
}

// Equal percentage column widths, matching the renderer's frame format.
void resetColumnWidths(QTextTable *table)
{
    QTextTableFormat tf = table->format();
    tf.setColumnWidthConstraints(
        QVector<QTextLength>(table->columns(),
                             QTextLength(QTextLength::PercentageLength,
                                         100.0 / table->columns())));
    table->setFormat(tf);
}

// Header bold is by position, never authored: a fresh render bolds every
// run of row 0 (visualFormat starts from the bold base and no token resets
// the weight) and bolds body runs only through the strong token. Rewrites
// fragment weights to exactly that after any row-membership change.
void fixupHeaderBold(QTextTable *table)
{
    for (int r = 0; r < table->rows(); ++r) {
        for (int c = 0; c < table->columns(); ++c) {
            const QTextTableCell cell = table->cellAt(r, c);
            const int cellEnd = cell.lastCursorPosition().position();
            for (QTextBlock b = cell.firstCursorPosition().block();
                 b.isValid() && b.position() <= cellEnd; b = b.next()) {
                // Typing attributes follow the row too.
                QTextCursor bc(b);
                QTextCharFormat bcf = b.charFormat();
                md::setBold(bcf, r == 0);
                bc.setBlockCharFormat(bcf);
                for (auto it = b.begin(); !it.atEnd(); ++it) {
                    const QTextFragment f = it.fragment();
                    if (!f.isValid() || f.text().isEmpty())
                        continue;
                    const QStringList tokens =
                        f.charFormat().property(PropInlineTokens).toStringList();
                    bool strong = false;
                    for (const QString &tok : tokens)
                        if (tok.startsWith(QLatin1String("strong:"))) {
                            strong = true;
                            break;
                        }
                    const bool bold = (r == 0) || strong;
                    if (md::isBold(f.charFormat()) == bold)
                        continue;
                    QTextCursor fix(b);
                    fix.setPosition(f.position());
                    fix.setPosition(f.position() + f.length(), QTextCursor::KeepAnchor);
                    QTextCharFormat fmt;
                    md::setBold(fmt, bold);
                    fix.mergeCharFormat(fmt);
                }
            }
        }
    }
}

// Cell content snapshot for the move/sort shuffles: the cell format plus
// every block's formats and fragments (inline tokens travel with the
// fragments, so content survives the round trip exactly).
struct CellSnapshot {
    QTextCharFormat cellFormat;
    struct Block {
        QTextBlockFormat format;
        QTextCharFormat charFormat;
        QList<QPair<QString, QTextCharFormat>> fragments;
    };
    QList<Block> blocks;
};

CellSnapshot captureCell(const QTextTableCell &cell)
{
    CellSnapshot snap;
    snap.cellFormat = cell.format();
    const int cellEnd = cell.lastCursorPosition().position();
    for (QTextBlock b = cell.firstCursorPosition().block();
         b.isValid() && b.position() <= cellEnd; b = b.next()) {
        CellSnapshot::Block blk;
        blk.format = b.blockFormat();
        blk.charFormat = b.charFormat();
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && !f.text().isEmpty())
                blk.fragments.push_back({f.text(), f.charFormat()});
        }
        snap.blocks.push_back(std::move(blk));
    }
    if (snap.blocks.isEmpty()) {
        CellSnapshot::Block blk;
        blk.format = cell.firstCursorPosition().block().blockFormat();
        blk.charFormat = cell.firstCursorPosition().block().charFormat();
        snap.blocks.push_back(std::move(blk));
    }
    return snap;
}

// Replaces a cell's content with a snapshot. The cell keeps its terminator
// (only [first, last) is cleared), so cells never merge.
void writeCell(QTextTableCell cell, const CellSnapshot &snap)
{
    QTextCursor cur = cell.firstCursorPosition();
    cur.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
    cur.removeSelectedText();
    cur = cell.firstCursorPosition();
    cell.setFormat(snap.cellFormat);
    bool first = true;
    for (const CellSnapshot::Block &blk : snap.blocks) {
        if (first) {
            cur.setBlockFormat(blk.format);
            cur.setBlockCharFormat(blk.charFormat);
            first = false;
        } else {
            cur.movePosition(QTextCursor::EndOfBlock);
            cur.insertBlock();
            cur.setBlockFormat(blk.format);
            cur.setBlockCharFormat(blk.charFormat);
        }
        for (const auto &frag : blk.fragments)
            cur.insertText(frag.first, frag.second);
        cur.movePosition(QTextCursor::EndOfBlock);
    }
}

// Captures the whole table row-major.
QList<QList<CellSnapshot>> captureGrid(const QTextTable *table)
{
    QList<QList<CellSnapshot>> grid;
    for (int r = 0; r < table->rows(); ++r) {
        QList<CellSnapshot> row;
        for (int c = 0; c < table->columns(); ++c)
            row.push_back(captureCell(table->cellAt(r, c)));
        grid.push_back(std::move(row));
    }
    return grid;
}

void writeGrid(QTextTable *table, const QList<QList<CellSnapshot>> &grid)
{
    for (int r = 0; r < grid.size(); ++r)
        for (int c = 0; c < grid[r].size(); ++c)
            writeCell(table->cellAt(r, c), grid[r][c]);
}

// Plain text of a cell, for the sort key (macOS content.string trimmed).
QString cellText(const CellSnapshot &snap)
{
    QString text;
    for (const CellSnapshot::Block &blk : snap.blocks) {
        if (!text.isEmpty())
            text += QLatin1Char('\n');
        for (const auto &frag : blk.fragments)
            text += frag.first;
    }
    return text.trimmed();
}

// Finder-like natural ordering, approximating macOS localizedStandardCompare:
// digit runs compare as numbers (so "10" sorts after "9"), everything else
// case-insensitively. QCollator's numeric mode is unreliable in this Qt
// build (verified empirically: "10" < "2" even with setNumericMode(true)),
// so the comparison is done by hand.
int naturalCompare(const QString &a, const QString &b)
{
    int i = 0, j = 0;
    while (i < a.length() && j < b.length()) {
        const QChar ca = a.at(i), cb = b.at(j);
        if (ca.isDigit() && cb.isDigit()) {
            int iEnd = i, jEnd = j;
            while (iEnd < a.length() && a.at(iEnd).isDigit())
                ++iEnd;
            while (jEnd < b.length() && b.at(jEnd).isDigit())
                ++jEnd;
            // Strip leading zeros (keeping one); the longer run is larger.
            int iSig = i, jSig = j;
            while (iSig < iEnd - 1 && a.at(iSig) == QLatin1Char('0'))
                ++iSig;
            while (jSig < jEnd - 1 && b.at(jSig) == QLatin1Char('0'))
                ++jSig;
            const int lenA = iEnd - iSig, lenB = jEnd - jSig;
            if (lenA != lenB)
                return lenA < lenB ? -1 : 1;
            for (int k = 0; k < lenA; ++k) {
                const QChar da = a.at(iSig + k), db = b.at(jSig + k);
                if (da != db)
                    return da < db ? -1 : 1;
            }
            i = iEnd;
            j = jEnd;
            continue;
        }
        const QChar la = ca.toLower(), lb = cb.toLower();
        if (la != lb)
            return la < lb ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.length())
        return 1;
    if (j < b.length())
        return -1;
    return 0;
}

// Runs a table mutation inside one undo edit block. The
// mutation returns false to abort (guards run before the block opens, so a
// refused command records no undo step).
bool runTableCommand(QTextEdit *editor, const std::function<bool()> &mutation)
{
    const ConformScope conform(editor);
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    const bool ok = mutation();
    edit.endEditBlock();
    return ok;
}

// GFM table plus TSV for a rectangular cell selection (macOS
// tableCellSelectionPayload / gfmTable): the rect's first row becomes the
// header, literal pipes are escaped, hard breaks travel as <br>.
bool tableCellRectPayload(const TableCellRect &rect, QString *markdown, QString *plainText)
{
    const QList<QPair<int, int>> cells = tableCellRectCells(rect);
    if (cells.size() <= 1 || rect.table.isNull())
        return false;
    QTextTable *table = rect.table.data();
    // Rect bounds, normalized (tableCellRectCells is already normalized).
    int minRow = cells.first().first, maxRow = cells.first().first;
    int minCol = cells.first().second, maxCol = cells.first().second;
    for (const auto &rc : cells) {
        minRow = qMin(minRow, rc.first);
        maxRow = qMax(maxRow, rc.first);
        minCol = qMin(minCol, rc.second);
        maxCol = qMax(maxCol, rc.second);
    }
    QList<QList<QPair<QString, QString>>> rows;
    for (int r = minRow; r <= maxRow; ++r) {
        QList<QPair<QString, QString>> row;
        for (int c = minCol; c <= maxCol; ++c) {
            const QTextTableCell cell = table->cellAt(r, c);
            const int cellEnd = cell.lastCursorPosition().position();
            md::Inlines inlines;
            QString plain;
            for (QTextBlock b = cell.firstCursorPosition().block();
                 b.isValid() && b.position() <= cellEnd; b = b.next()) {
                md::Inlines part = md::inlinesForRange(b, b.position(), b.position() + b.length() - 1);
                if (part.empty())
                    continue;
                if (!inlines.empty())
                    inlines.push_back(md::Inline::plain(QStringLiteral(" ")));
                for (const md::Inline &in : part)
                    inlines.push_back(in);
                for (auto it = b.begin(); !it.atEnd(); ++it) {
                    const QTextFragment f = it.fragment();
                    if (f.isValid() && !f.text().isEmpty()
                        && !f.charFormat().boolProperty(PropInlinePrefix))
                        plain += f.text();
                }
            }
            plain.replace(QChar::LineSeparator, QLatin1Char(' '));
            row.push_back({md::serializeInlines(inlines, true), plain});
        }
        rows.push_back(row);
    }
    if (rows.isEmpty())
        return false;

    const int width = rows.first().size();
    auto rowLine = [width](const QList<QPair<QString, QString>> &row, bool plain) {
        QStringList parts;
        for (int i = 0; i < width; ++i)
            parts.push_back(i < row.size() ? (plain ? row[i].second : row[i].first) : QString());
        return parts.join(plain ? QStringLiteral("\t") : QStringLiteral(" | "));
    };
    QStringList lines;
    lines.push_back(QStringLiteral("| ") + rowLine(rows.first(), false) + QStringLiteral(" |"));
    QStringList sep;
    for (int i = 0; i < width; ++i)
        sep.push_back(QStringLiteral("---"));
    lines.push_back(QStringLiteral("| ") + sep.join(QStringLiteral(" | ")) + QStringLiteral(" |"));
    QStringList tsv;
    tsv.push_back(rowLine(rows.first(), true));
    for (int r = 1; r < rows.size(); ++r) {
        lines.push_back(QStringLiteral("| ") + rowLine(rows[r], false) + QStringLiteral(" |"));
        tsv.push_back(rowLine(rows[r], true));
    }
    *markdown = lines.join(QLatin1Char('\n'));
    *plainText = tsv.join(QLatin1Char('\n'));
    return true;
}

} // namespace

QList<QPair<int, int>> tableCellRectCells(const TableCellRect &rect)
{
    QList<QPair<int, int>> cells;
    if (!rect.placed())
        return cells;
    QTextTable *table = rect.table.data();
    const int r0 = qMax(0, qMin(rect.anchorRow, rect.headRow));
    const int r1 = qMin(table->rows() - 1, qMax(rect.anchorRow, rect.headRow));
    const int c0 = qMax(0, qMin(rect.anchorCol, rect.headCol));
    const int c1 = qMin(table->columns() - 1, qMax(rect.anchorCol, rect.headCol));
    for (int r = r0; r <= r1; ++r)
        for (int c = c0; c <= c1; ++c)
            cells.push_back({r, c});
    return cells;
}

bool clearTableCellRect(QTextEdit *editor, const TableCellRect &rect)
{
    const QList<QPair<int, int>> cells = tableCellRectCells(rect);
    if (cells.size() <= 1 || !editor)
        return false;
    QTextTable *table = rect.table.data();
    QTextCursor edit = editor->textCursor();
    edit.beginEditBlock();
    // Clear from the last cell to the first so earlier positions stay valid
    // (macOS clears sorted by descending location). Only [first, last) is
    // removed — the cell terminator stays, so cells never merge.
    for (int i = cells.size() - 1; i >= 0; --i) {
        const QTextTableCell cell = table->cellAt(cells[i].first, cells[i].second);
        QTextCursor cur = cell.firstCursorPosition();
        cur.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
        cur.removeSelectedText();
    }
    // Caret collapses into the top-left cell (macOS: min location).
    const QPair<int, int> topLeft = cells.first();
    editor->setTextCursor(table->cellAt(topLeft.first, topLeft.second).firstCursorPosition());
    edit.endEditBlock();
    return true;
}

QTextTable *tableAtPosition(const QTextDocument *doc, int pos, int *row, int *col)
{
    if (!doc || pos < 0 || pos >= doc->characterCount())
        return nullptr;
    QTextCursor cursor(const_cast<QTextDocument *>(doc));
    cursor.setPosition(pos);
    QTextTable *table = qobject_cast<QTextTable *>(cursor.currentFrame());
    if (!table)
        return nullptr;
    for (int r = 0; r < table->rows(); ++r)
        for (int c = 0; c < table->columns(); ++c) {
            const QTextTableCell cell = table->cellAt(r, c);
            if (pos >= cell.firstCursorPosition().position()
                && pos <= cell.lastCursorPosition().position()) {
                if (row)
                    *row = r;
                if (col)
                    *col = c;
                return table;
            }
        }
    return nullptr;
}

QTextTable *tableAtCursor(const QTextEdit *editor, int *row, int *col)
{
    if (!editor)
        return nullptr;
    return tableAtPosition(editor->document(), editor->textCursor().position(), row, col);
}

bool handleTableTabKey(QTextEdit *editor, bool shift)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;

    if (shift) {
        // Previous cell in row-major order; a consumed no-op on the first.
        if (row == 0 && col == 0)
            return true;
        const int prevRow = col == 0 ? row - 1 : row;
        const int prevCol = col == 0 ? table->columns() - 1 : col - 1;
        setCursorToCell(editor, table, prevRow, prevCol);
        return true;
    }

    if (row == table->rows() - 1 && col == table->columns() - 1) {
        // Last cell: Tab appends a row (macOS insertTableRowAtEnd).
        runTableCommand(editor, [table]() {
            table->appendRows(1);
            fixupNewRow(table, table->rows() - 1);
            fixupHeaderBold(table);
            return true;
        });
        setCursorToCell(editor, table, table->rows() - 1, 0);
        return true;
    }
    const int nextRow = col == table->columns() - 1 ? row + 1 : row;
    const int nextCol = col == table->columns() - 1 ? 0 : col + 1;
    setCursorToCell(editor, table, nextRow, nextCol);
    return true;
}

bool handleTableVerticalMove(QTextEdit *editor, bool up, qreal &goalX, bool &hasGoalX)
{
    QTextCursor cursor = editor->textCursor();
    if (cursor.hasSelection())
        return false;
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    const int targetRow = up ? row - 1 : row + 1;
    if (targetRow < 0 || targetRow >= table->rows())
        return false; // table edge: the default movement leaves the table

    const QTextBlock block = cursor.block();
    QTextLayout *layout = block.layout();
    if (!layout || layout->lineCount() == 0)
        return false;
    const int posInBlock = cursor.position() - block.position();
    int lineIndex = -1;
    for (int i = 0; i < layout->lineCount(); ++i) {
        const QTextLine line = layout->lineAt(i);
        if (posInBlock >= line.textStart()
            && posInBlock <= line.textStart() + line.textLength()) {
            lineIndex = i;
            break;
        }
    }
    if (lineIndex < 0)
        return false;
    // Wrapped cells still step line by line before leaving the cell.
    if (up ? lineIndex > 0 : lineIndex < layout->lineCount() - 1)
        return false;

    QTextDocument *doc = editor->document();
    QAbstractTextDocumentLayout *docLayout = doc->documentLayout();
    const QTextLine line = layout->lineAt(lineIndex);
    if (!hasGoalX) {
        goalX = docLayout->blockBoundingRect(block).x() + line.rect().x()
                + line.cursorToX(posInBlock - line.textStart());
        hasGoalX = true;
    }

    const QTextBlock targetBlock = table->cellAt(targetRow, col).firstCursorPosition().block();
    QTextLayout *targetLayout = targetBlock.layout();
    if (!targetLayout || targetLayout->lineCount() == 0)
        return false;
    const QTextLine targetLine = up ? targetLayout->lineAt(targetLayout->lineCount() - 1)
                                    : targetLayout->lineAt(0);
    const qreal relX = goalX - docLayout->blockBoundingRect(targetBlock).x()
                       - targetLine.rect().x();
    const int posInLine = targetLine.xToCursor(relX);
    int destination = targetBlock.position() + targetLine.textStart() + posInLine;
    // Clamp to the target line and the cell's content (macOS clamps to the
    // line's character range intersected with the cell content range).
    const int lineStart = targetBlock.position() + targetLine.textStart();
    const int lineEnd = lineStart + targetLine.textLength();
    const int cellStart = table->cellAt(targetRow, col).firstCursorPosition().position();
    const int cellEnd = table->cellAt(targetRow, col).lastCursorPosition().position();
    destination = qMax(lineStart, qMin(destination, lineEnd));
    destination = qMax(cellStart, qMin(destination, cellEnd));

    QTextCursor move(doc);
    move.setPosition(destination);
    editor->setTextCursor(move);
    editor->ensureCursorVisible();
    return true;
}

bool handleTableEnterKey(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    QTextCursor cursor = editor->textCursor();

    // At the very start of the first cell Enter opens a line above the table.
    // Anywhere else it moves down the column, and out below the last row; it
    // never splits a cell, which Markdown cannot represent.
    if (row == 0 && col == 0 && !cursor.hasSelection() && cursor.positionInBlock() == 0) {
        QTextDocument *doc = editor->document();
        const QStringList path = tablePath(table);
        QTextBlock before = doc->findBlock(table->firstPosition() - 1);
        const bool reusableRemnant = before.isValid() && before.text().isEmpty()
            && before.blockFormat().intProperty(PropBlockKind) == KindParagraph
            && before.blockFormat().property(PropBlockPath).toStringList() == path;
        runTableCommand(editor, [editor, table, before, reusableRemnant, path]() {
            QTextCursor cur;
            if (reusableRemnant) {
                // The empty block in front of the frame already is the body
                // line above the table (document start, or the remnant after
                // a previous table); the caret just moves into it.
                cur = QTextCursor(before);
                if (md::DocumentLayout::takesNoSpace(before))
                    setLineOpen(before, true);
            } else {
                // Insert a new empty block between the preceding block and
                // the frame (verified: insertBlock at the preceding block's
                // end pushes the frame down and leaves it intact).
                cur = QTextCursor(before);
                cur.movePosition(QTextCursor::EndOfBlock);
                cur.insertBlock();
                QTextBlockFormat bf;
                bf.setProperty(PropBlockKind, KindParagraph);
                bf.setProperty(PropBlockPath, path);
                bf.setProperty(PropBlockAlign, 0);
                cur.setBlockFormat(bf);
                QTextCharFormat cf;
                cf.setFont(md::RenderStyle::of(editor->document()).body);
                cur.setBlockCharFormat(cf);
                cur.movePosition(QTextCursor::StartOfBlock);
            }
            editor->setTextCursor(cur);
            return true;
        });
        return true;
    }
    if (row + 1 < table->rows())
        editor->setTextCursor(table->cellAt(row + 1, col).lastCursorPosition());
    else
        stepBelowTable(editor, table, tablePath(table));
    return true;
}

bool handleTableHardBreakKey(QTextEdit *editor)
{
    int row = -1, col = -1;
    if (!tableAtCursor(editor, &row, &col))
        return false;
    QTextCursor cursor = editor->textCursor();
    QTextCharFormat ambient = cursor.charFormat();
    clearHighlight(ambient, editor->document());

    cursor.beginEditBlock();
    if (cursor.hasSelection())
        cursor.removeSelectedText();
    // The break character carries the hard-break token so the live document
    // matches a fresh render node for node; the reverse mapping also reads
    // a bare line separator as a hard break.
    QTextCharFormat br = ambient;
    QStringList tokens = br.property(PropInlineTokens).toStringList();
    tokens.push_back(QStringLiteral("hard: "));
    br.setProperty(PropInlineTokens, tokens);
    cursor.insertText(QString(QChar::LineSeparator), br);
    // Typed text after the break must not inherit the break token
    // (macOS restores typingAttributes the same way).
    cursor.setCharFormat(ambient);
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    return true;
}

bool addTableRowAbove(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    runTableCommand(editor, [table, row]() {
        table->insertRows(row, 1);
        fixupNewRow(table, row);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row, 0);
    return true;
}

bool addTableRowBelow(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    runTableCommand(editor, [table, row]() {
        table->insertRows(row + 1, 1);
        fixupNewRow(table, row + 1);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row + 1, 0);
    return true;
}

bool addTableColumnLeft(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    runTableCommand(editor, [table, col]() {
        table->insertColumns(col, 1);
        fixupNewColumn(table, col);
        resetColumnWidths(table);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row, col);
    return true;
}

bool addTableColumnRight(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    runTableCommand(editor, [table, col]() {
        table->insertColumns(col + 1, 1);
        fixupNewColumn(table, col + 1);
        resetColumnWidths(table);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row, col + 1);
    return true;
}

bool deleteTableRow(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (table->rows() <= 1)
        return false; // macOS refuses silently
    runTableCommand(editor, [table, row]() {
        table->removeRows(row, 1);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, qMin(row, table->rows() - 1), 0);
    return true;
}

bool deleteTableColumn(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (table->columns() <= 1) {
        QApplication::beep();
        return false;
    }
    runTableCommand(editor, [table, col]() {
        table->removeColumns(col, 1);
        resetColumnWidths(table);
        return true;
    });
    setCursorToCell(editor, table, row, qMin(col, table->columns() - 1));
    return true;
}

bool moveTableRowUp(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (row == 0) {
        QApplication::beep();
        return false;
    }
    runTableCommand(editor, [table, row]() {
        QList<QList<CellSnapshot>> grid = captureGrid(table);
        grid.swapItemsAt(row, row - 1);
        writeGrid(table, grid);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row - 1, col);
    return true;
}

bool moveTableRowDown(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (row >= table->rows() - 1) {
        QApplication::beep();
        return false;
    }
    runTableCommand(editor, [table, row]() {
        QList<QList<CellSnapshot>> grid = captureGrid(table);
        grid.swapItemsAt(row, row + 1);
        writeGrid(table, grid);
        fixupHeaderBold(table);
        return true;
    });
    setCursorToCell(editor, table, row + 1, col);
    return true;
}

bool moveTableColumnLeft(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (col == 0) {
        QApplication::beep();
        return false;
    }
    runTableCommand(editor, [table, col]() {
        QList<QList<CellSnapshot>> grid = captureGrid(table);
        for (QList<CellSnapshot> &r : grid)
            r.swapItemsAt(col, col - 1);
        writeGrid(table, grid);
        return true;
    });
    setCursorToCell(editor, table, row, col - 1);
    return true;
}

bool moveTableColumnRight(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (col >= table->columns() - 1) {
        QApplication::beep();
        return false;
    }
    runTableCommand(editor, [table, col]() {
        QList<QList<CellSnapshot>> grid = captureGrid(table);
        for (QList<CellSnapshot> &r : grid)
            r.swapItemsAt(col, col + 1);
        writeGrid(table, grid);
        return true;
    });
    setCursorToCell(editor, table, row, col + 1);
    return true;
}

bool sortTableByCurrentColumn(QTextEdit *editor, bool ascending)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    if (table->rows() <= 2) {
        QApplication::beep();
        return false;
    }
    QList<QList<CellSnapshot>> grid = captureGrid(table);
    // Body rows only; the header never moves. Empty keys sort last in both
    // directions; ties keep the original order (macOS localizedStandardCompare
    // with an index tiebreak).
    QList<int> order;
    for (int r = 1; r < grid.size(); ++r)
        order.push_back(r);
    const QList<int> original = order;
    std::stable_sort(order.begin(), order.end(), [&grid, col, ascending](int a, int b) {
        const QString ka = col < grid[a].size() ? cellText(grid[a][col]) : QString();
        const QString kb = col < grid[b].size() ? cellText(grid[b][col]) : QString();
        if (ka.isEmpty() != kb.isEmpty())
            return kb.isEmpty();
        const int cmp = naturalCompare(ka, kb);
        return ascending ? cmp < 0 : cmp > 0;
    });
    if (order == original)
        return false; // already sorted: records no undo step
    int newRow = 0;
    runTableCommand(editor, [table, &grid, &order, row, col, &newRow]() {
        QList<QList<CellSnapshot>> sorted;
        sorted.push_back(grid[0]);
        for (int r : order)
            sorted.push_back(grid[r]);
        writeGrid(table, sorted);
        fixupHeaderBold(table);
        newRow = row == 0 ? 0 : order.indexOf(row) + 1;
        return true;
    });
    setCursorToCell(editor, table, newRow, col);
    return true;
}

bool deleteTable(QTextEdit *editor)
{
    int row = -1, col = -1;
    QTextTable *table = tableAtCursor(editor, &row, &col);
    if (!table)
        return false;
    QTextDocument *doc = editor->document();

    // Qt has no frame-removal API and every plain range deletion either
    // leaves the frame behind or merges the paragraphs around it (probed).
    // Recipe: capture the block after the frame, delete [first-1, last+1)
    // (frame gone, neighbours merged), then split the merged block at the
    // old boundary and restore the following block's format.
    const int first = table->firstPosition();
    const int last = table->lastPosition();
    const QTextBlock beforeBlock = doc->findBlock(first - 1);
    const QTextBlock afterBlock = doc->findBlock(last + 1);
    const QString beforeText = beforeBlock.isValid()
        ? beforeBlock.text().left(first - 1 - beforeBlock.position()) : QString();
    const QString afterText = afterBlock.isValid() ? afterBlock.text() : QString();
    const QTextBlockFormat afterFormat =
        afterBlock.isValid() ? afterBlock.blockFormat() : QTextBlockFormat();
    const QTextCharFormat afterCharFormat =
        afterBlock.isValid() ? afterBlock.charFormat() : QTextCharFormat();
    const int caretBase = first - 1;

    runTableCommand(editor, [doc, first, last, beforeText, afterText, afterFormat,
                             afterCharFormat, caretBase, editor]() {
        QTextCursor cur(doc);
        cur.setPosition(qMax(0, first - 1));
        cur.setPosition(qMin(doc->characterCount() - 1, last + 1), QTextCursor::KeepAnchor);
        cur.removeSelectedText();

        if (!beforeText.isEmpty() && !afterText.isEmpty()) {
            // The neighbours merged into one block; split them apart again.
            QTextBlock merged = doc->findBlock(qMin(caretBase, doc->characterCount() - 1));
            if (merged.isValid() && merged.text() == beforeText + afterText) {
                QTextCursor split(merged);
                const int splitPos = merged.position() + beforeText.length();
                split.setPosition(splitPos);
                split.insertBlock();
                // The split leaves the separator at splitPos; the following
                // block starts right after it.
                QTextBlock following = doc->findBlock(splitPos + 1);
                if (following.isValid() && following.text() == afterText) {
                    QTextCursor fc(following);
                    fc.setBlockFormat(afterFormat);
                    fc.setBlockCharFormat(afterCharFormat);
                }
            }
        }
        QTextCursor caret(doc);
        caret.setPosition(qMin(caretBase, doc->characterCount() - 1));
        editor->setTextCursor(caret);
        return true;
    });
    return true;
}

// ---------------------------------------------------------------- clipboard

namespace {

// Clipboard mime types carrying Markdown source (macOS writes public.markdown
// and net.daringfireball.markdown; text/markdown is the freedesktop type).
const char *kMarkdownMimeTypes[] = {
    "text/markdown",
    "public.markdown",
    "net.daringfireball.markdown",
};

// Insert a source block's fragments at the cursor with their char formats
// (inline tokens and marker prefixes travel with the fragments).
void insertFragments(QTextCursor &cursor, const QTextBlock &src)
{
    for (auto it = src.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid() || f.text().isEmpty())
            continue;
        cursor.insertText(f.text(), f.charFormat());
    }
}

// Insert src as a whole new block after the cursor's current block.
void insertBlockAfter(QTextCursor &cursor, const QTextBlock &src)
{
    cursor.movePosition(QTextCursor::EndOfBlock);
    cursor.insertBlock();
    cursor.setBlockFormat(src.blockFormat());
    cursor.setBlockCharFormat(src.charFormat());
    insertFragments(cursor, src);
    cursor.movePosition(QTextCursor::EndOfBlock);
}

// Copy a rendered table into the target, cells and cell blocks included.
// Leaves the cursor in the block after the table (Qt keeps a remnant block
// there) and reports it through `adoptEmpty` so the next pasted block can
// adopt that remnant instead of leaving a stray empty paragraph.
QTextTable *insertTableCopy(QTextCursor &cursor, const QTextTable *src, QTextDocument *target,
                             bool &adoptEmpty)
{
    QTextTable *dst = cursor.insertTable(src->rows(), src->columns(), src->format());
    if (!dst)
        return nullptr;
    for (int r = 0; r < src->rows(); ++r) {
        for (int c = 0; c < src->columns(); ++c) {
            const QTextTableCell sc = src->cellAt(r, c);
            QTextTableCell dc = dst->cellAt(r, c);
            dc.setFormat(sc.format());
            QTextCursor cc = dc.firstCursorPosition();
            const int cellEnd = sc.lastCursorPosition().position();
            bool first = true;
            for (QTextBlock b = sc.firstCursorPosition().block();
                 b.isValid() && b.position() <= cellEnd; b = b.next()) {
                if (first) {
                    cc.setBlockFormat(b.blockFormat());
                    cc.setBlockCharFormat(b.charFormat());
                    insertFragments(cc, b);
                    cc.movePosition(QTextCursor::EndOfBlock);
                    first = false;
                } else {
                    insertBlockAfter(cc, b);
                }
            }
        }
    }
    int after = dst->lastPosition() + 1;
    if (after >= target->characterCount())
        after = target->characterCount() - 1;
    cursor.setPosition(after);
    adoptEmpty = true;
    return dst;
}

// Remap the structural ids of a freshly rendered fragment so they cannot
// collide with the target document's ids (buildTree groups by path tokens;
// a shared list id would merge the pasted list into an existing one).
void remapFragmentIds(QTextDocument *doc)
{
    QHash<int, int> listIds, itemIds, quoteIds, rawIds;
    const auto fresh = [](QHash<int, int> &map, int old) {
        auto it = map.constFind(old);
        if (it != map.constEnd())
            return it.value();
        const int value = md::nextGroupId();
        map.insert(old, value);
        return value;
    };
    std::function<void(QTextFrame *)> walk = [&](QTextFrame *frame) {
        for (auto it = frame->begin(); !it.atEnd(); ++it) {
            if (QTextFrame *child = it.currentFrame()) {
                walk(child);
                continue;
            }
            const QTextBlock block = it.currentBlock();
            if (!block.isValid())
                continue;
            QTextBlockFormat bf = block.blockFormat();
            QStringList path = bf.property(PropBlockPath).toStringList();
            for (QString &tok : path) {
                QStringList parts = tok.split(QLatin1Char(':'));
                if (tok.startsWith(QLatin1String("i:")) && parts.size() >= 3) {
                    parts[1] = QString::number(fresh(listIds, parts[1].toInt()));
                    parts[2] = QString::number(fresh(itemIds, parts[2].toInt()));
                    tok = parts.join(QLatin1Char(':'));
                } else if (tok.startsWith(QLatin1String("q:")) && parts.size() >= 2) {
                    parts[1] = QString::number(fresh(quoteIds, parts[1].toInt()));
                    tok = parts.join(QLatin1Char(':'));
                }
            }
            bf.setProperty(PropBlockPath, path);
            const int groupId = bf.intProperty(PropBlockGroupId);
            if (groupId != 0)
                bf.setProperty(PropBlockGroupId, fresh(listIds, groupId));
            const int rawId = bf.intProperty(PropBlockRawId);
            if (rawId != 0)
                bf.setProperty(PropBlockRawId, fresh(rawIds, rawId));
            QTextCursor bc(block);
            bc.setBlockFormat(bf);
        }
    };
    walk(doc->rootFrame());
}

// Insert a parsed fragment at the cursor with its structure: block formats
// and inline tokens travel from an offscreen render. Semantics (v1, noted
// in the plan where they differ from macOS):
// - one inline block merges into the current paragraph; into an empty
//   paragraph it adopts the block format (heading/list metadata travels);
// - multi-block fragments insert as whole blocks — into an empty paragraph
//   the first block adopts it, mid-text the block splits at the cursor and
//   the fragment lands between the halves;
// - one undo step for the whole paste.
bool pasteFragment(QTextEdit *editor, const md::Document &fragment, const md::RenderStyle &style)
{
    QTextDocument temp;
    temp.setUndoRedoEnabled(false);
    md::renderToDocument(fragment, &temp, style);
    remapFragmentIds(&temp);

    struct Child {
        QTextBlock block;
        const QTextTable *table = nullptr;
    };
    QList<Child> children;
    for (auto it = temp.rootFrame()->begin(); !it.atEnd(); ++it) {
        if (it.currentBlock().isValid())
            children.append({it.currentBlock(), nullptr});
        else if (auto *t = qobject_cast<QTextTable *>(it.currentFrame()))
            children.append({QTextBlock(), t});
    }
    if (children.isEmpty())
        return false;

    QTextCursor cursor = editor->textCursor();
    QTextDocument *target = editor->document();
    QList<QTextTable *> insertedTables;
    cursor.beginEditBlock();
    if (cursor.hasSelection())
        cursor.removeSelectedText();

    const bool singleInline = children.size() == 1 && !children[0].table;
    const bool targetEmpty = blockIsEmpty(cursor.block());

    if (singleInline) {
        const QTextBlock src = children[0].block;
        if (targetEmpty) {
            // Block identity travels into an empty paragraph (macOS
            // testCopiedHeadingPastesWithHeadingMetadata).
            cursor.setBlockFormat(src.blockFormat());
            cursor.setBlockCharFormat(src.charFormat());
        }
        insertFragments(cursor, src);
        cursor.movePosition(QTextCursor::EndOfBlock);
    } else if (targetEmpty) {
        bool adoptEmpty = true;
        for (const Child &ch : children) {
            if (ch.table) {
                if (QTextTable *t = insertTableCopy(cursor, ch.table, target, adoptEmpty))
                    insertedTables.append(t);
                continue;
            }
            if (adoptEmpty && blockIsEmpty(cursor.block())) {
                cursor.setBlockFormat(ch.block.blockFormat());
                cursor.setBlockCharFormat(ch.block.charFormat());
                insertFragments(cursor, ch.block);
                cursor.movePosition(QTextCursor::EndOfBlock);
                adoptEmpty = false;
            } else {
                insertBlockAfter(cursor, ch.block);
                adoptEmpty = false;
            }
        }
    } else {
        // Mid-text: insert whole blocks at the cursor. At a block edge no
        // split is needed; mid-block the block splits at the cursor and the
        // fragment lands between the halves (macOS merges the edge
        // paragraphs; noted as a deviation). The marker zone counts as the
        // block start. A split at the block start can leave an empty remnant
        // block (an empty list item would serialize as real content), so it
        // is removed after the insert.
        const int posInBlock = cursor.positionInBlock();
        const int textLen = cursor.block().length() - 1;
        QTextBlock splitFrom;
        bool adoptEmpty = false;
        const QTextBlock above = cursor.block().previous();
        if (posInBlock <= prefixLength(cursor.block())
            && (!above.isValid() || QTextCursor(above).currentTable())) {
            // Nothing to continue from: open an empty line for the first block.
            cursor.setPosition(cursor.block().position());
            cursor.insertBlock();
            cursor.movePosition(QTextCursor::PreviousBlock);
            adoptEmpty = true;
        } else if (posInBlock <= prefixLength(cursor.block())) {
            cursor.movePosition(QTextCursor::PreviousBlock);
            cursor.movePosition(QTextCursor::EndOfBlock);
        } else if (posInBlock < textLen) {
            splitFrom = cursor.block();
            cursor.insertBlock();
            cursor.movePosition(QTextCursor::PreviousBlock);
            cursor.movePosition(QTextCursor::EndOfBlock);
        }
        for (const Child &ch : children) {
            if (ch.table) {
                if (QTextTable *t = insertTableCopy(cursor, ch.table, target, adoptEmpty))
                    insertedTables.append(t);
                continue;
            }
            if (adoptEmpty && blockIsEmpty(cursor.block())) {
                cursor.setBlockFormat(ch.block.blockFormat());
                cursor.setBlockCharFormat(ch.block.charFormat());
                insertFragments(cursor, ch.block);
                cursor.movePosition(QTextCursor::EndOfBlock);
                adoptEmpty = false;
            } else {
                insertBlockAfter(cursor, ch.block);
            }
        }

        // Remove the empty remnant a block-start split can leave behind (it
        // would serialize as real content — an empty list item).
        if (splitFrom.isValid() && blockIsEmpty(splitFrom)) {
            QTextCursor rc(splitFrom);
            rc.movePosition(QTextCursor::StartOfBlock);
            rc.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            rc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
            rc.removeSelectedText();
        }
    }

    // A table takes the place of the empty line it was pasted on, and leaves
    // none below it unless it ends the document.
    for (const QTextTable *table : insertedTables) {
        const QTextBlock above = target->findBlock(table->firstPosition() - 1);
        const int at = above.position();
        if (isBlankLine(above) && at > 0 && !tableAtPosition(target, at - 1)) {
            QTextCursor c(target);
            c.setPosition(at - 1);
            c.setPosition(at, QTextCursor::KeepAnchor);
            c.removeSelectedText();
        }
        const QTextBlock below = target->findBlock(table->lastPosition() + 1);
        if (isBlankLine(below) && below.next().isValid()
            && !tableAtPosition(target, below.next().position())) {
            QTextCursor c(target);
            c.setPosition(below.position());
            c.setPosition(below.next().position(), QTextCursor::KeepAnchor);
            c.removeSelectedText();
        }
    }
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    return true;
}

// Port of macOS escapingLeadingBlockMarkers: cell text is inline-only, so a
// line that looks like a block marker must stay literal when copied. The
// backslash is inserted from match positions rather than a replacement
// string to keep the escaping explicit.
QString escapeLeadingBlockMarkers(const QString &markdown)
{
    static const QRegularExpression re(QStringLiteral(
        "(?m)^([ \\t]{0,3})([#>|+-]|\\*(?=[ \\t]|$)|[*_](?=(?:[ \\t]*[*_]){2}[ \\t]*$)"
        "|\\d+(?=[.)](?:[ \\t]|$))|`(?=``)|~(?=~~))"));
    QString out;
    int pos = 0;
    auto it = re.globalMatch(markdown);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += markdown.mid(pos, m.capturedStart(2) - pos);
        out += QLatin1Char('\\');
        out += m.captured(2);
        pos = m.capturedEnd(2);
    }
    out += markdown.mid(pos);
    return out;
}

} // namespace

QMimeData *copyData(const QTextEdit *editor, const TableCellRect *rect)
{
    if (!editor)
        return nullptr;
    // Rectangular cell selection: GFM table plus TSV (macOS
    // tableCellSelectionPayload). AppKit refuses to write a discontiguous
    // selection itself, so this path never defers to the default copy.
    if (rect && rect->multiCell()) {
        QString markdown, plainText;
        if (!tableCellRectPayload(*rect, &markdown, &plainText))
            return nullptr;
        auto *mime = new QMimeData;
        mime->setText(plainText);
        mime->setData(QStringLiteral("text/markdown"), markdown.toUtf8());
        return mime;
    }
    QTextCursor cursor = editor->textCursor();
    if (!cursor.hasSelection())
        return nullptr;
    QTextDocument *doc = editor->document();
    const int from = cursor.selectionStart();
    const int to = cursor.selectionEnd();

    QString markdown;
    QString plainText;

    // Selection inside a single table cell: the cell's inline content, with
    // leading block markers escaped (macOS writeSelection's cell branch).
    QTextCursor c1(doc);
    c1.setPosition(from);
    QTextCursor c2(doc);
    c2.setPosition(qMax(from, to - 1));
    auto *t1 = qobject_cast<QTextTable *>(c1.currentFrame());
    auto *t2 = qobject_cast<QTextTable *>(c2.currentFrame());
    if (t1 && t1 == t2 && t1->cellAt(c1) == t1->cellAt(c2)) {
        const QTextTableCell cell = t1->cellAt(c1);
        const int cellEnd = cell.lastCursorPosition().position();
        md::Inlines inlines;
        QString plain;
        for (QTextBlock b = cell.firstCursorPosition().block();
             b.isValid() && b.position() <= cellEnd; b = b.next()) {
            const int s = qMax(from, b.position());
            const int e = qMin(to, b.position() + b.length() - 1);
            if (e <= s)
                continue;
            md::Inlines part = md::inlinesForRange(b, s, e);
            if (part.empty())
                continue;
            if (!inlines.empty())
                inlines.push_back(md::Inline::plain(QStringLiteral(" ")));
            for (const md::Inline &in : part)
                inlines.push_back(in);
            // Plain text straight from the fragments (inline model nodes
            // like emphasis carry their text in children, not in .text).
            for (auto fit = b.begin(); !fit.atEnd(); ++fit) {
                const QTextFragment f = fit.fragment();
                if (!f.isValid() || f.text().isEmpty()
                    || f.charFormat().boolProperty(PropInlinePrefix))
                    continue;
                const int fs = qMax(s, f.position());
                const int fe = qMin(e, f.position() + f.length());
                if (fe > fs)
                    plain += f.text().mid(fs - f.position(), fe - fs);
            }
        }
        if (inlines.empty())
            return nullptr;
        markdown = escapeLeadingBlockMarkers(md::serializeInlines(inlines));
        plainText = plain;
    } else {
        bool endsMidBlock = false;
        md::Document fragment = md::modelForRange(doc, from, to, &endsMidBlock);
        if (fragment.blocks.empty()) {
            // Nothing serializable (e.g. an all-marker selection): copy the
            // rendered plain text so cut still puts something on the
            // clipboard.
            QString text = cursor.selectedText();
            text.replace(QChar(0x2029), QLatin1Char('\n'));
            auto *mime = new QMimeData;
            mime->setText(text);
            return mime;
        }
        markdown = md::serializeDocument(fragment);
        if (endsMidBlock && markdown.endsWith(QLatin1Char('\n')))
            markdown.chop(1); // inline-fragment copy carries no trailing newline
        plainText = markdown; // macOS: the plain string is the Markdown source
    }

    auto *mime = new QMimeData;
    mime->setText(plainText);
    mime->setData(QStringLiteral("text/markdown"), markdown.toUtf8());
    return mime;
}

bool handleCopyKey(QTextEdit *editor, const TableCellRect *rect)
{
    QMimeData *data = copyData(editor, rect);
    if (!data)
        return false;
    QGuiApplication::clipboard()->setMimeData(data);
    return true;
}

bool handleCutKey(QTextEdit *editor, const TableCellRect *rect)
{
    if (!editor || editor->isReadOnly())
        return false;
    const ConformScope conform(editor);
    // Cut over a cell rectangle: copy the rect payload, then empty its
    // cells as one undo step (macOS cut over a rect).
    if (rect && rect->multiCell()) {
        QTextCursor outer = editor->textCursor();
        outer.beginEditBlock();
        handleCopyKey(editor, rect);
        clearTableCellRect(editor, *rect);
        outer.endEditBlock();
        return true;
    }
    if (!editor->textCursor().hasSelection())
        return false;
    // macOS cut: copy, then deleteSelectedText — the normalized delete —
    // grouped as one undo step (nested edit blocks merge).
    QTextCursor outer = editor->textCursor();
    outer.beginEditBlock();
    handleCopyKey(editor);
    if (!handleSelectionDelete(editor, false)) {
        QTextCursor c = editor->textCursor();
        c.removeSelectedText();
        editor->setTextCursor(c);
    }
    outer.endEditBlock();
    return true;
}

md::Inline plainInline(const QString &text)
{
    md::Inline in;
    in.kind = md::Inline::Text;
    in.text = text;
    return in;
}

std::vector<md::Inlines> plainLines(const QString &text)
{
    std::vector<md::Inlines> lines;
    for (const QString &line : text.split(QLatin1Char('\n')))
        if (const QString kept = line.trimmed(); !kept.isEmpty())
            lines.push_back({plainInline(kept)});
    return lines;
}

// A cell holds inline text only: every pasted block becomes a line of it.
void appendLines(const md::Blocks &blocks, std::vector<md::Inlines> &lines)
{
    for (const md::Block &b : blocks) {
        if (b.kind == md::Block::CodeBlock || b.kind == md::Block::Html) {
            for (const md::Inlines &line : plainLines(b.text))
                lines.push_back(line);
        } else if (!b.inlines.empty()) {
            lines.push_back(b.inlines);
        }
        appendLines(b.children, lines);
        for (const md::ListItem &item : b.items)
            appendLines(item.blocks, lines);
        for (const auto &row : b.rows) {
            md::Inlines line;
            for (const md::TableCell &cell : row) {
                if (cell.content.empty())
                    continue;
                if (!line.empty())
                    line.push_back(plainInline(QStringLiteral(" ")));
                line.insert(line.end(), cell.content.begin(), cell.content.end());
            }
            if (!line.empty())
                lines.push_back(line);
        }
    }
}

bool pasteIntoCell(QTextEdit *editor, const std::vector<md::Inlines> &lines)
{
    md::Block all;
    for (const md::Inlines &line : lines) {
        if (!all.inlines.empty()) {
            md::Inline br;
            br.kind = md::Inline::HardBreak;
            all.inlines.push_back(br);
        }
        all.inlines.insert(all.inlines.end(), line.begin(), line.end());
    }
    if (all.inlines.empty())
        return false;
    md::Document fragment;
    fragment.blocks.push_back(all);
    QTextDocument temp;
    temp.setUndoRedoEnabled(false);
    md::renderToDocument(fragment, &temp, md::RenderStyle::of(editor->document()));
    QTextCursor cursor = editor->textCursor();
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    insertFragments(cursor, temp.begin());
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    return true;
}

bool handlePasteKey(QTextEdit *editor)
{
    return pasteData(editor, QGuiApplication::clipboard()->mimeData());
}

bool pasteData(QTextEdit *editor, const QMimeData *mime)
{
    if (!editor || editor->isReadOnly())
        return false;
    const ConformScope conform(editor);
    QTextCursor cursor = editor->textCursor();
    // Code, HTML and metadata take pasted text as it is.
    const bool inCell = qobject_cast<QTextTable *>(cursor.currentFrame());
    const int kind = cursor.block().blockFormat().intProperty(PropBlockKind);
    if (kind == KindCodeBlock || kind == KindFrontmatter || kind == KindHtml)
        return false;

    if (!mime)
        return false;

    QString markdown;
    for (const char *type : kMarkdownMimeTypes) {
        if (mime->hasFormat(QLatin1String(type))) {
            markdown = QString::fromUtf8(mime->data(QLatin1String(type)));
            break;
        }
    }
    if (markdown.isEmpty()) {
        const QString plain = mime->text();
        if (!plain.isEmpty() && md::looksLikeMarkdown(plain))
            markdown = plain;
        else if (inCell && plain.contains(QLatin1Char('\n')))
            return pasteIntoCell(editor, plainLines(plain));
    }
    if (markdown.isEmpty())
        return false;

    // macOS parses pasted Markdown with frontmatter disabled.
    md::Document fragment = md::parseDocument(markdown, false);
    if (fragment.blocks.empty())
        return false;
    if (inCell) {
        std::vector<md::Inlines> lines;
        appendLines(fragment.blocks, lines);
        if (lines.empty())
            lines = plainLines(markdown);
        return pasteIntoCell(editor, lines);
    }
    return pasteFragment(editor, fragment, md::RenderStyle::of(editor->document()));
}

bool insertTableOfContents(QTextEdit *editor)
{
    const auto contents = md::tableOfContents(editor->document());
    if (!contents || !acceptsBlocks(editor))
        return false;
    const ConformScope conform(editor);
    const md::RenderStyle style = md::RenderStyle::of(editor->document());
    QTextCursor step(editor->document());
    step.beginEditBlock();
    if (!editor->textCursor().hasSelection())
        leaveItemOrCode(editor);
    // An empty line of its own, which the list then takes.
    QTextCursor place;
    insertOwnBlock(editor, bodyBlockFormat, [&place](QTextCursor at) { place = at; });
    place.setKeepPositionOnInsert(false);
    const QTextCursor after = editor->textCursor();
    editor->setTextCursor(place);
    const bool inserted = pasteFragment(editor, *contents, style);
    editor->setTextCursor(after);
    step.endEditBlock();
    return inserted;
}

} // namespace Editing
