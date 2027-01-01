#include "DocumentRenderer.h"

#include "DocumentLayout.h"

#include "Properties.h"
#include "Serializer.h"
#include "studio/StudioTheme.h"

#include <QDataStream>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QScreen>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextOption>
#include <QTextLayout>
#include <QTextTable>

#include <algorithm>
#include <deque>
#include <QHash>
#include <QRegularExpression>

namespace md {

int nextGroupId()
{
    static int id = 0;
    return ++id;
}

RenderStyle RenderStyle::system(const DocumentPreferences &preferences)
{
    RenderStyle s;
    s.body = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (!preferences.bodyFont.isEmpty())
        s.body.setFamily(preferences.bodyFont);
    s.body.setPointSizeF(preferences.fontSize);

    s.heading = s.body;
    if (!preferences.headingFont.isEmpty())
        s.heading.setFamily(preferences.headingFont);
    s.rightToLeft = preferences.rightToLeft;

    s.mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    s.mono.setPointSizeF(qMax(6.0, preferences.fontSize - 1.0)); // spec codeFont: body - 1
    s.labelFont = s.mono;
    s.labelFont.setPointSizeF(10.0); // macOS language label: monospaced 10 medium
    s.labelFont.setWeight(QFont::Medium);
    if (QGuiApplication::primaryScreen())
        s.ptToPx = QGuiApplication::primaryScreen()->logicalDotsPerInch() / 72.0;

    const Studio::Palette p = Studio::currentPalette();
    s.link = p.link;
    s.codeBackground = p.fill;
    s.highlightBackground = p.highlight;
    s.quoteBackground = p.quote;
    s.quoteBar = p.decorationBorder;
    s.codeSurface = p.codeBlock;
    s.codeBorder = p.codeBlockBorder;
    s.codeLabel = p.tertiary;
    s.tableBorder = p.lineStrong;
    s.accent = p.accent;
    s.onAccent = p.onAccent;
    s.checkboxBorder = p.secondary;
    s.imageSurface = p.quote;
    s.imageBorder = p.lineStrong;
    s.imageText = p.ink;
    s.imageDetail = p.secondary;
    return s;
}

QFont::Weight boldWeight(const QString &family)
{
    static QHash<QString, QFont::Weight> known;
    const auto it = known.constFind(family);
    if (it != known.cend())
        return *it;
    QFont::Weight weight = QFont::Bold;
    const QString resolved = QFontInfo(QFont(family)).family(); // "Sans" and the like are aliases
    const QStringList styles = QFontDatabase::styles(resolved);
    for (const QString &style : styles)
        if (QFontDatabase::weight(resolved, style) == QFont::Bold)
            weight = QFont::Weight(QFont::Bold - 1);
    known.insert(family, weight);
    return weight;
}

void setBold(QTextCharFormat &format, bool bold)
{
    const QString family = format.fontFamilies().toStringList().value(0);
    format.setFontWeight(bold ? boldWeight(family.isEmpty() ? RenderStyle::system().body.family() : family)
                              : QFont::Normal);
}

bool isBold(const QTextCharFormat &format)
{
    return format.fontWeight() >= QFont::DemiBold;
}

RenderStyle RenderStyle::of(const QTextDocument *doc)
{
    const DocumentLayout *layout = DocumentLayout::of(doc);
    return layout ? layout->style() : system();
}

RenderStyle RenderStyle::forPrint(const DocumentPreferences &preferences)
{
    RenderStyle s = system(preferences);
    const Studio::Palette p = Studio::paletteFor(Studio::currentTheme(), Studio::Appearance::Light);
    s.link = p.link;
    s.codeBackground = p.fill;
    s.highlightBackground = p.highlight;
    s.quoteBackground = p.quote;
    s.quoteBar = p.decorationBorder;
    s.codeSurface = p.codeBlock;
    s.codeBorder = p.codeBlockBorder;
    s.codeLabel = p.tertiary;
    s.tableBorder = p.lineStrong;
    s.accent = p.accent;
    s.onAccent = p.onAccent;
    s.checkboxBorder = p.secondary;
    s.imageSurface = p.quote;
    s.imageBorder = p.lineStrong;
    s.imageText = p.ink;
    s.imageDetail = p.secondary;
    return s;
}

qreal RenderStyle::headingSize(int level) const
{
    static const qreal absolute[6] = {32, 26, 22, 18, 16, 15};
    const int i = qBound(1, level, 6) - 1;
    return qRound(absolute[i] * body.pointSizeF() / 12.0);
}

qreal RenderStyle::headingEmphasis(int level) const
{
    return (6 - qBound(1, level, 6)) * 2 * body.pointSizeF() / 12.0;
}

namespace {

const QChar kSep = QChar(0x1f);

// ------------------------------------------------------------ inline runs

// A run of text plus the stack of inline wrappers it sits inside, outermost first.
// Wrapper tokens: "strong:*", "em:_", "strike", "link:<url>\x1f<title>", "auto:<url>".
// A final leaf token turns the run into a node of its own: "code", "img:<url>\x1f<title>\x1f<alt>",
// "soft", "hard:\\" / "hard: ".
struct Run
{
    QString text;
    QStringList tokens;
};

bool isLeaf(const QString &tok)
{
    return tok == QLatin1String("code") || tok == QLatin1String("soft") || tok.startsWith(QLatin1String("hard:"))
        || tok.startsWith(QLatin1String("img:"));
}

void flattenInlines(const Inlines &inlines, const QStringList &path, std::vector<Run> &out)
{
    for (const Inline &in : inlines) {
        switch (in.kind) {
        case Inline::Text:
            if (!in.text.isEmpty())
                out.push_back({in.text, path});
            break;
        case Inline::Code:
            if (!in.text.isEmpty())
                out.push_back({in.text, path + QStringList{QStringLiteral("code")}});
            break;
        case Inline::Emphasis:
            flattenInlines(in.children, path + QStringList{QStringLiteral("em:") + (in.text.isEmpty() ? QStringLiteral("*") : in.text)}, out);
            break;
        case Inline::Strong:
            flattenInlines(in.children, path + QStringList{QStringLiteral("strong:") + (in.text.isEmpty() ? QStringLiteral("*") : in.text)}, out);
            break;
        case Inline::Strike:
            flattenInlines(in.children, path + QStringList{QStringLiteral("strike")}, out);
            break;
        case Inline::Underline:
            flattenInlines(in.children, path + QStringList{QStringLiteral("underline")}, out);
            break;
        case Inline::Highlight:
            flattenInlines(in.children, path + QStringList{QStringLiteral("highlight")}, out);
            break;
        case Inline::Link: {
            const QString tok = in.autolink ? QStringLiteral("auto:") + in.url
                                            : QStringLiteral("link:") + in.url + kSep + in.title;
            flattenInlines(in.children, path + QStringList{tok}, out);
            break;
        }
        case Inline::Image:
            out.push_back({QString(QChar::ObjectReplacementCharacter),
                           path + QStringList{QStringLiteral("img:") + in.url + kSep + in.title + kSep + in.text}});
            break;
        case Inline::SoftBreak:
            out.push_back({QStringLiteral(" "), path + QStringList{QStringLiteral("soft")}});
            break;
        case Inline::HardBreak:
            out.push_back({QString(QChar::LineSeparator),
                           path + QStringList{QStringLiteral("hard:") + (in.text == QLatin1String("\\") ? QStringLiteral("\\") : QStringLiteral(" "))}});
            break;
        }
    }
}

ImageReference imageOfToken(const QString &tok)
{
    const QStringList parts = tok.mid(4).split(kSep);
    return {parts.value(0), parts.value(1), parts.mid(2).join(kSep)};
}

// Neighbours with the same format share a fragment, and text typed next to a
// break or an image can take on its format. Each break and image becomes a run
// of its own again, and the text loses the token.
void addRuns(std::vector<Run> &runs, const QString &text, const QStringList &tokens)
{
    const QString leaf = tokens.isEmpty() ? QString() : tokens.last();
    if (!isLeaf(leaf) || leaf == QLatin1String("code")) {
        runs.push_back({text, tokens});
        return;
    }
    const QChar mark = leaf == QLatin1String("soft") ? QChar(QLatin1Char(' '))
        : leaf.startsWith(QLatin1String("img:"))     ? QChar(QChar::ObjectReplacementCharacter)
                                                     : QChar(QChar::LineSeparator);
    for (const QChar c : text)
        runs.push_back({QString(c), c == mark ? tokens : tokens.mid(0, tokens.size() - 1)});
}

Inline hardBreak(const QString &style)
{
    Inline br;
    br.kind = Inline::HardBreak;
    br.text = style;
    return br;
}

void appendText(Inlines &out, const QString &text)
{
    // A Shift+Enter typed in the editor is a bare line separator inside plain text.
    const QStringList parts = text.split(QChar::LineSeparator);
    for (int i = 0; i < parts.size(); ++i) {
        if (i > 0)
            out.push_back(hardBreak(QString()));
        if (!parts[i].isEmpty())
            out.push_back(Inline::plain(parts[i]));
    }
}

Inlines buildInlines(const std::vector<Run> &runs, size_t begin, size_t end, int depth)
{
    Inlines out;
    size_t i = begin;
    while (i < end) {
        const Run &r = runs[i];
        if (int(r.tokens.size()) == depth) {
            QString text;
            for (; i < end && int(runs[i].tokens.size()) == depth; ++i)
                text += runs[i].text;
            appendText(out, text);
            continue;
        }
        const QString &tok = r.tokens[depth];
        if (isLeaf(tok)) {
            if (tok == QLatin1String("code")) {
                QString text;
                for (; i < end && int(runs[i].tokens.size()) > depth && runs[i].tokens[depth] == tok; ++i)
                    text += runs[i].text;
                Inline in;
                in.kind = Inline::Code;
                in.text = text;
                out.push_back(in);
            } else if (tok == QLatin1String("soft")) {
                Inline br;
                br.kind = Inline::SoftBreak;
                out.push_back(br);
                ++i;
            } else if (tok.startsWith(QLatin1String("hard:"))) {
                out.push_back(hardBreak(tok.mid(5) == QLatin1String("\\") ? QStringLiteral("\\") : QString()));
                ++i;
            } else {
                const ImageReference image = imageOfToken(tok);
                Inline in;
                in.kind = Inline::Image;
                in.url = image.url;
                in.title = image.title;
                in.text = image.alt;
                out.push_back(in);
                ++i;
            }
            continue;
        }
        size_t j = i;
        while (j < end && int(runs[j].tokens.size()) > depth && runs[j].tokens[depth] == tok)
            ++j;
        Inline in;
        in.children = buildInlines(runs, i, j, depth + 1);
        if (tok.startsWith(QLatin1String("strong:"))) {
            in.kind = Inline::Strong;
            in.text = tok.mid(7);
        } else if (tok.startsWith(QLatin1String("em:"))) {
            in.kind = Inline::Emphasis;
            in.text = tok.mid(3);
        } else if (tok == QLatin1String("strike")) {
            in.kind = Inline::Strike;
        } else if (tok == QLatin1String("underline")) {
            in.kind = Inline::Underline;
        } else if (tok == QLatin1String("highlight")) {
            in.kind = Inline::Highlight;
        } else if (tok.startsWith(QLatin1String("auto:"))) {
            in.kind = Inline::Link;
            in.autolink = true;
            in.url = tok.mid(5);
        } else {
            const QStringList parts = tok.mid(5).split(kSep);
            in.kind = Inline::Link;
            in.url = parts.value(0);
            in.title = parts.value(1);
        }
        out.push_back(in);
        i = j;
    }
    return out;
}

QTextCharFormat visualFormat(const QStringList &tokens, const QTextCharFormat &base, const RenderStyle &style)
{
    QTextCharFormat f = base;
    for (const QString &tok : tokens) {
        if (tok.startsWith(QLatin1String("strong:"))) {
            setBold(f, true);
        } else if (tok.startsWith(QLatin1String("em:"))) {
            f.setFontItalic(true);
        } else if (tok == QLatin1String("strike")) {
            f.setFontStrikeOut(true);
        } else if (tok == QLatin1String("underline")) {
            f.setFontUnderline(true);
        } else if (tok == QLatin1String("highlight")) {
            f.setBackground(style.highlightBackground);
        } else if (tok == QLatin1String("code")) {
            f.setFont(style.mono);
            f.setFontPointSize(base.fontPointSize() > 0 ? base.fontPointSize() * 0.92 : style.mono.pointSizeF());
            f.setBackground(style.codeBackground);
        } else if (tok.startsWith(QLatin1String("link:")) || tok.startsWith(QLatin1String("auto:"))) {
            const QString url = tok.mid(tok.startsWith(QLatin1String("auto:")) ? 5 : 5).split(kSep).value(0);
            f.setAnchor(true);
            f.setAnchorHref(url);
            f.setFontUnderline(true);
            f.setForeground(style.link);
        }
    }
    f.setProperty(InlineTokens, tokens);
    return f;
}

void insertRuns(QTextCursor &cur, const Inlines &inlines, const QTextCharFormat &base, const RenderStyle &style)
{
    std::vector<Run> runs;
    flattenInlines(inlines, {}, runs);
    for (const Run &r : runs)
        cur.insertText(r.text, visualFormat(r.tokens, base, style));
}

// ------------------------------------------------------------- block flat

struct Item
{
    QStringList path;
    const Block *leaf = nullptr;
    QString prefix;
    int itemDepth = 0;
    int quoteDepth = 0;
    bool tight = false;
    int groupId = 0;
    int groupKind = GroupNone;
    int markerKind = MarkerNone;
};

QString bulletGlyphForDepth(int itemDepth)
{
    // macOS cycles •, ◦, ▪ by nesting level (0, 1, 2, ...).
    static const QChar glyphs[3] = {QChar(0x2022), QChar(0x25E6), QChar(0x25AA)};
    return QString(glyphs[qMax(0, itemDepth - 1) % 3]);
}

class Flattener
{
public:
    std::vector<Item> out;

    void blocks(const Blocks &bs, const QStringList &path, int itemDepth, int quoteDepth, bool tight)
    {
        for (const Block &b : bs) {
            if (b.kind == Block::Quote) {
                const int savedId = m_groupId, savedKind = m_groupKind, savedMarker = m_markerKind;
                m_groupId = nextGroupId();
                m_groupKind = GroupQuote;
                m_markerKind = MarkerNone;
                const QStringList p = path + QStringList{QStringLiteral("q:%1").arg(m_groupId)};
                if (b.children.empty())
                    emitEmpty(p, itemDepth, quoteDepth + 1, tight);
                else
                    blocks(b.children, p, itemDepth, quoteDepth + 1, tight);
                m_groupId = savedId;
                m_groupKind = savedKind;
                m_markerKind = savedMarker;
            } else if (b.kind == Block::List) {
                list(b, path, itemDepth, quoteDepth);
            } else {
                addLeaf(&b, path, itemDepth, quoteDepth, tight);
            }
        }
    }

private:
    void list(const Block &b, const QStringList &path, int itemDepth, int quoteDepth)
    {
        const int listId = nextGroupId();
        const int savedId = m_groupId, savedKind = m_groupKind, savedMarker = m_markerKind;
        for (size_t idx = 0; idx < b.items.size(); ++idx) {
            const ListItem &item = b.items[idx];
            const QString tok = QStringLiteral("i:%1:%2:%3:%4:%5:%6:%7")
                                    .arg(listId).arg(nextGroupId()).arg(b.ordered ? 1 : 0).arg(b.marker)
                                    .arg(b.start).arg(b.loose ? 1 : 0)
                                    .arg(item.isTask ? (item.checked ? 2 : 1) : 0);
            QString prefix = item.isTask ? (item.checked ? QStringLiteral("\u2611") : QStringLiteral("\u2610"))
                : b.ordered ? QString::number(b.start + int(idx)) + b.marker
                            : bulletGlyphForDepth(itemDepth + 1);
            m_pending = prefix + QLatin1Char('\t');
            m_groupId = listId;
            m_groupKind = b.loose ? GroupListLoose : GroupListTight;
            m_markerKind = item.isTask ? MarkerTask : b.ordered ? MarkerNumbered : MarkerBullet;
            const QStringList p = path + QStringList{tok};
            if (item.blocks.empty())
                emitEmpty(p, itemDepth + 1, quoteDepth, !b.loose);
            else {
                // An item that only nests a list still shows its own marker.
                if (item.blocks.front().kind == Block::List)
                    emitEmpty(p, itemDepth + 1, quoteDepth, !b.loose);
                blocks(item.blocks, p, itemDepth + 1, quoteDepth, !b.loose);
            }
            m_pending.clear();
        }
        m_groupId = savedId;
        m_groupKind = savedKind;
        m_markerKind = savedMarker;
    }

    void emitEmpty(const QStringList &path, int itemDepth, int quoteDepth, bool tight)
    {
        m_synthetic.emplace_back();
        addLeaf(&m_synthetic.back(), path, itemDepth, quoteDepth, tight);
    }

    void addLeaf(const Block *leaf, const QStringList &path, int itemDepth, int quoteDepth, bool tight)
    {
        const bool takesPrefix = leaf->kind == Block::Paragraph || leaf->kind == Block::Heading;
        if (!m_pending.isEmpty() && !takesPrefix) {
            // The marker needs a line of its own when the item opens with a code block, table, ...
            m_synthetic.emplace_back();
            out.push_back({path, &m_synthetic.back(), m_pending, itemDepth, quoteDepth, tight,
                           m_groupId, m_groupKind, m_markerKind});
            m_pending.clear();
        }
        out.push_back({path, leaf, takesPrefix ? m_pending : QString(), itemDepth, quoteDepth, tight,
                       m_groupId, m_groupKind, m_markerKind});
        if (takesPrefix)
            m_pending.clear();
    }

    QString m_pending;
    int m_groupId = 0;
    int m_groupKind = GroupNone;
    int m_markerKind = MarkerNone;
    std::deque<Block> m_synthetic;
};

QTextBlockFormat blockFormatFor(const Item &it, const Block &leaf)
{
    QTextBlockFormat bf;
    bf.setProperty(BlockKind, int(leaf.kind));
    bf.setProperty(BlockPath, it.path);
    bf.setProperty(BlockGroupId, it.groupId);
    bf.setProperty(BlockGroupKind, it.groupKind);
    bf.setProperty(BlockMarkerKind, it.markerKind);
    return bf;
}

QTextCharFormat baseCharFormat(const Block &leaf, const RenderStyle &style)
{
    QTextCharFormat cf;
    if (leaf.kind == Block::Heading) {
        cf.setFont(style.heading);
        cf.setFontPointSize(style.headingSize(leaf.level));
        setBold(cf, true);
    } else {
        cf.setFont(style.body);
    }
    return cf;
}

QTextCharFormat monoCharFormat(const RenderStyle &style)
{
    QTextCharFormat cf;
    cf.setFont(style.mono);
    return cf;
}

// Starts a new block at the cursor, reusing the document's empty block when `fresh`.
void startBlock(QTextCursor &cur, bool &fresh, const QTextBlockFormat &bf, const QTextCharFormat &cf)
{
    if (fresh) {
        cur.setBlockFormat(bf);
        cur.setBlockCharFormat(cf);
    } else {
        cur.insertBlock(bf, cf);
    }
    fresh = false;
}

// The block a table needs in front of or behind it when no object is there.
void makePlain(QTextCursor &cur, const RenderStyle &style)
{
    QTextBlockFormat bf;
    bf.setProperty(BlockKind, int(Block::Paragraph));
    bf.setProperty(BlockPath, QStringList());
    cur.setBlockFormat(bf);
    cur.setBlockCharFormat(baseCharFormat(Block(), style));
}

void renderTable(QTextCursor &cur, bool &fresh, const Item &it, const RenderStyle &style)
{
    const Block &b = *it.leaf;
    const int rows = int(b.rows.size());
    const int cols = b.rows.empty() ? 0 : int(b.rows[0].size());
    if (rows == 0 || cols == 0)
        return;

    // At the end of the current block, insertTable leaves no empty block in
    // front of the table. In an empty one (at the document's start or after
    // another table) it does; that block cannot be removed, and the layout
    // gives it no height.
    if (fresh)
        makePlain(cur, style);
    else
        cur.movePosition(QTextCursor::EndOfBlock);
    QTextTableFormat tf;
    tf.setCellSpacing(0);
    QTextTable *table = cur.insertTable(rows, cols, tf);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            QTextCursor cc = table->cellAt(r, c).firstCursorPosition();
            QTextBlockFormat bf;
            bf.setProperty(BlockKind, int(Block::Paragraph));
            bf.setProperty(BlockPath, it.path);
            const Block::Align a = c < int(b.aligns.size()) ? b.aligns[c] : Block::Align::None;
            bf.setProperty(BlockAlign, int(a));
            bf.setAlignment(a == Block::Align::Center ? Qt::AlignHCenter
                            : a == Block::Align::Right ? Qt::AlignRight : Qt::AlignLeft);
            QTextCharFormat cf;
            cf.setFont(style.body);
            if (r == 0)
                setBold(cf, true);
            cc.setBlockFormat(bf);
            cc.setBlockCharFormat(cf);
            insertRuns(cc, b.rows[r][c].content, cf, style);
        }
    }
    cur = table->lastCursorPosition();
    cur.movePosition(QTextCursor::NextBlock);
    makePlain(cur, style);
    fresh = true;
}

// Group identity from a block path's innermost token, mirroring the
// Flattener: a q: token makes a quote group, an i: token a list group whose
// looseness the token carries (field 6). Tokens append in descent order and
// the Flattener overrides the group as it descends, so the last token wins.
void deriveGroupFromPath(const QStringList &path, int &groupId, int &groupKind)
{
    groupId = 0;
    groupKind = GroupNone;
    for (const QString &tok : path) {
        if (tok.startsWith(QLatin1String("q:"))) {
            groupKind = GroupQuote;
            groupId = tok.mid(2).toInt();
        } else if (tok.startsWith(QLatin1String("i:"))) {
            const QStringList p = tok.split(QLatin1Char(':'));
            groupKind = p.value(6) == QLatin1String("1") ? GroupListLoose : GroupListTight;
            groupId = p.value(1).toInt();
        }
    }
}

// Writes the blocks at the cursor: over its empty block when `fresh`, after
// its block otherwise.
void renderBlocks(const Blocks &source, QTextCursor &cur, bool fresh, const RenderStyle &style)
{
    Flattener flat;
    flat.blocks(source, {}, 0, 0, true);

    for (const Item &it : flat.out) {
        const Block &leaf = *it.leaf;
        switch (leaf.kind) {
        case Block::Table:
            renderTable(cur, fresh, it, style);
            break;
        case Block::Divider: {
            QTextBlockFormat bf = blockFormatFor(it, leaf);
            bf.setProperty(BlockRawText, leaf.text);
            startBlock(cur, fresh, bf, baseCharFormat(leaf, style));
            break;
        }
        case Block::CodeBlock:
        case Block::Html:
        case Block::Frontmatter: {
            const QStringList lines = leaf.text.split(QLatin1Char('\n'));
            const int id = nextGroupId();
            for (int i = 0; i < lines.size(); ++i) {
                QTextBlockFormat bf = blockFormatFor(it, leaf);
                bf.setProperty(BlockRawId, id);
                bf.setProperty(BlockFence, leaf.fence);
                bf.setProperty(BlockInfo, leaf.info);
                startBlock(cur, fresh, bf, monoCharFormat(style));
                if (!lines[i].isEmpty())
                    cur.insertText(lines[i], monoCharFormat(style));
            }
            break;
        }
        case Block::Paragraph:
        case Block::Heading: {
            QTextBlockFormat bf = blockFormatFor(it, leaf);
            bf.setProperty(BlockLevel, leaf.level);
            bf.setProperty(BlockSetext, leaf.setext);
            const QTextCharFormat base = baseCharFormat(leaf, style);
            startBlock(cur, fresh, bf, base);
            if (!it.prefix.isEmpty()) {
                QTextCharFormat pf = base;
                pf.setProperty(InlinePrefix, true);
                if (it.markerKind == MarkerTask)
                    pf.setForeground(Qt::transparent); // painted as crisp vector box by Surfaces
                cur.insertText(it.prefix, pf);
            }
            insertRuns(cur, leaf.inlines, base, style);
            break;
        }
        case Block::Quote:
        case Block::List:
            break; // flattened away
        }
    }
}

// What one top-level text block or table shows and means, without the group
// ids, which differ between any two renderings.
QByteArray blockKey(const QTextBlock &block)
{
    QByteArray key;
    QDataStream out(&key, QIODevice::WriteOnly);
    const QTextBlockFormat format = block.blockFormat();
    for (const int property : {int(BlockKind), int(BlockLevel), int(BlockSetext), int(BlockGroupKind),
                               int(BlockMarkerKind), int(BlockAlign)})
        out << format.intProperty(property);
    for (const int property : {int(BlockRawText), int(BlockFence), int(BlockInfo)})
        out << format.stringProperty(property);
    for (const QString &token : format.property(BlockPath).toStringList()) {
        QStringList parts = token.split(QLatin1Char(':'));
        for (int i = 1; i < parts.size() && i <= (parts[0] == QLatin1String("i") ? 2 : 1); ++i)
            parts[i].clear();
        out << parts;
    }
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        out << fragment.text() << fragment.charFormat().property(InlineTokens).toStringList();
    }
    return key;
}

struct TopLevel
{
    QByteArray key;
    int start = 0;
    int end = 0;        // the position after its last character
    bool plain = false; // a paragraph or heading outside any container
};

QList<TopLevel> topLevel(const QTextDocument *doc)
{
    QList<TopLevel> list;
    for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it) {
        TopLevel item;
        if (const auto *table = qobject_cast<QTextTable *>(it.currentFrame())) {
            QDataStream out(&item.key, QIODevice::WriteOnly);
            out << table->rows() << table->columns();
            for (QTextBlock b = table->firstCursorPosition().block();
                 b.isValid() && b.position() <= table->lastPosition(); b = b.next())
                out << blockKey(b);
            item.start = table->firstPosition() - 1;
            item.end = table->lastPosition() + 1;
        } else if (const QTextBlock block = it.currentBlock(); block.isValid()) {
            const int kind = block.blockFormat().intProperty(BlockKind);
            item.key = blockKey(block);
            item.start = block.position();
            item.end = block.position() + block.length() - 1;
            item.plain = (kind == Block::Paragraph || kind == Block::Heading) && block.length() > 1
                && block.blockFormat().property(BlockPath).toStringList().isEmpty();
        }
        list.append(item);
    }
    return list;
}

bool isPlain(const Block &block)
{
    return (block.kind == Block::Paragraph || block.kind == Block::Heading) && !block.inlines.empty();
}

// The index of the model block that plain top-level block number `ordinal`
// (from 0) was rendered from.
size_t plainIndex(const Blocks &blocks, int ordinal)
{
    for (size_t i = 0; i < blocks.size(); ++i)
        if (isPlain(blocks[i]) && ordinal-- == 0)
            return i;
    return blocks.size();
}

void replaceRange(QTextDocument *target, int from, int to, bool fresh, const Blocks &blocks,
                  const RenderStyle &style)
{
    QTextCursor cur(target);
    cur.setPosition(from);
    cur.setPosition(to, QTextCursor::KeepAnchor);
    cur.removeSelectedText();
    if (fresh)
        makePlain(cur, style);
    renderBlocks(blocks, cur, fresh, style);
}

} // namespace

void renderToDocument(const Document &doc, QTextDocument *target, const RenderStyle &style)
{
    const bool undo = target->isUndoRedoEnabled();
    target->setUndoRedoEnabled(false);
    target->clear();
    DocumentLayout::install(target, style)->contentIsCurrent();

    QTextCursor cur(target);
    cur.beginEditBlock();
    renderBlocks(doc.blocks, cur, true, style);
    cur.endEditBlock();
    target->setModified(false);
    target->setUndoRedoEnabled(undo);
}

bool replaceContent(QTextDocument *target, const Document &doc, const RenderStyle &style, bool joinUndo)
{
    QTextDocument wanted;
    wanted.setUndoRedoEnabled(false);
    renderToDocument(doc, &wanted, style);

    const QList<TopLevel> before = topLevel(target), after = topLevel(&wanted);
    qsizetype prefix = 0;
    while (prefix < before.size() && prefix < after.size() && before[prefix].key == after[prefix].key)
        ++prefix;
    if (prefix == before.size() && prefix == after.size())
        return false;
    qsizetype suffix = 0;
    while (suffix < before.size() - prefix && suffix < after.size() - prefix
           && before[before.size() - 1 - suffix].key == after[after.size() - 1 - suffix].key)
        ++suffix;
    // Cut only at plain paragraphs, so no list, quote, code block or table is
    // ever put together from old and new halves.
    while (prefix > 0 && !before[prefix - 1].plain)
        --prefix;
    while (suffix > 0 && !before[before.size() - suffix].plain)
        --suffix;

    QTextCursor step(target);
    if (joinUndo)
        step.joinPreviousEditBlock();
    else
        step.beginEditBlock();

    const auto plainBefore = [&after](qsizetype index) {
        return int(std::count_if(after.begin(), after.begin() + index,
                                 [](const TopLevel &item) { return item.plain; }));
    };
    const int from = prefix > 0 ? before[prefix - 1].end : 0;
    const size_t firstBlock = prefix > 0 ? plainIndex(doc.blocks, plainBefore(prefix) - 1) + 1 : 0;
    // The first kept paragraph below is written again: the text before it then
    // ends where a paragraph ends, whatever it was.
    const int to = suffix > 0 ? before[before.size() - suffix].end : target->characterCount() - 1;
    const size_t endBlock = suffix > 0
        ? plainIndex(doc.blocks, plainBefore(after.size() - suffix)) + 1 : doc.blocks.size();
    if (firstBlock <= endBlock && endBlock <= doc.blocks.size())
        replaceRange(target, from, to, prefix == 0,
                     Blocks(doc.blocks.begin() + firstBlock, doc.blocks.begin() + endBlock), style);
    step.endEditBlock();
    // Checked once the edit is closed: Qt finds new tables only then.
    if (serializeDocument(documentToModel(target)) != serializeDocument(documentToModel(&wanted))) {
        qWarning("Writing the changed blocks alone went wrong; the document was replaced whole");
        step.joinPreviousEditBlock();
        replaceRange(target, 0, target->characterCount() - 1, true, doc.blocks, style);
        step.endEditBlock();
    }
    return true;
}

// ---------------------------------------------------------------- images

std::optional<ImageReference> imageOf(const QTextFormat &format)
{
    for (const QString &token : format.property(InlineTokens).toStringList())
        if (token.startsWith(QLatin1String("img:")))
            return imageOfToken(token);
    return std::nullopt;
}

void setImage(QTextCharFormat &format, const ImageReference &image)
{
    QStringList tokens = format.property(InlineTokens).toStringList();
    tokens.removeIf([](const QString &token) { return token.startsWith(QLatin1String("img:")); });
    format.setProperty(InlineTokens,
                       tokens << QStringLiteral("img:") + image.url + kSep + image.title + kSep + image.alt);
}

void forEachImage(const QTextBlock &block, const std::function<void(int, const ImageReference &)> &visit)
{
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const QString text = fragment.text();
        if (!text.contains(QChar::ObjectReplacementCharacter))
            continue;
        const auto image = imageOf(fragment.charFormat());
        for (int i = 0; image && i < text.size(); ++i)
            if (text[i] == QChar::ObjectReplacementCharacter)
                visit(fragment.position() + i, *image);
    }
}

QString readableText(const QTextBlock &block)
{
    QString text = block.text();
    int added = 0;
    forEachImage(block, [&](int position, const ImageReference &image) {
        text.replace(position - block.position() + added, 1, image.alt);
        added += int(image.alt.size()) - 1;
    });
    return text;
}

// --------------------------------------------------------------- reverse

namespace {

struct Flat
{
    QStringList path;
    Block leaf;
    int rawId = 0;
};

bool isCodeRun(const Run &run) { return run.tokens.contains(QLatin1String("code")); }

// Markdown has no way to write blank space around the lines of a paragraph; a
// table cell may hold any breaks.
Inlines inlinesOfBlock(const QTextBlock &block, bool inCell = false)
{
    std::vector<Run> runs;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid() || f.text().isEmpty())
            continue;
        const QTextCharFormat cf = f.charFormat();
        if (cf.boolProperty(InlinePrefix))
            continue;
        const QString text = f.text();
        QStringList tokens = cf.property(InlineTokens).toStringList();
        // Code holds plain text only: other styles go around it, and a line
        // break or image inside a selection turned into code stays itself.
        if (tokens.removeAll(QStringLiteral("code")) > 0
            && (tokens.isEmpty() || !isLeaf(tokens.last())))
            tokens << QStringLiteral("code");
        addRuns(runs, text, tokens);
    }
    if (inCell)
        return buildInlines(runs, 0, runs.size(), 0);

    // Nothing blank at the start of a line, at the end, or between breaks.
    std::vector<Run> kept;
    const auto dropTrailing = [&kept](bool breaks) {
        while (!kept.empty() && !isCodeRun(kept.back())) {
            QString &text = kept.back().text;
            const bool soft = !kept.back().tokens.isEmpty() && kept.back().tokens.last() == QLatin1String("soft");
            if (!breaks && (soft || text.back() != QLatin1Char(' ')))
                return;
            if (text.back() != QLatin1Char(' ') && text.back() != QChar::LineSeparator)
                return;
            text.chop(1);
            if (text.isEmpty())
                kept.pop_back();
        }
    };
    bool lineStart = true;
    for (Run &run : runs) {
        const bool soft = !run.tokens.isEmpty() && run.tokens.last() == QLatin1String("soft");
        if (isCodeRun(run)) {
            lineStart = false;
        } else {
            QString text;
            for (const QChar c : std::as_const(run.text)) {
                const bool breaks = soft || c == QChar::LineSeparator;
                if (lineStart && (breaks || c == QLatin1Char(' ')))
                    continue;
                if (breaks) {
                    while (text.endsWith(QLatin1Char(' ')))
                        text.chop(1);
                    if (text.isEmpty())
                        dropTrailing(false);
                }
                text += c;
                lineStart = breaks;
            }
            run.text = text;
        }
        if (!run.text.isEmpty())
            kept.push_back(std::move(run));
    }
    dropTrailing(true);
    return buildInlines(kept, 0, kept.size(), 0);
}

void addBlock(std::vector<Flat> &flats, const QTextBlock &block)
{
    const QTextBlockFormat bf = block.blockFormat();
    const auto kind = Block::Kind(bf.intProperty(BlockKind));
    Flat f;
    f.path = bf.property(BlockPath).toStringList();
    f.leaf.kind = kind;

    switch (kind) {
    case Block::Heading:
        f.leaf.level = bf.intProperty(BlockLevel);
        f.leaf.setext = bf.boolProperty(BlockSetext);
        f.leaf.inlines = inlinesOfBlock(block);
        break;
    case Block::Divider:
        f.leaf.text = bf.stringProperty(BlockRawText);
        break;
    case Block::CodeBlock:
    case Block::Html:
    case Block::Frontmatter: {
        f.rawId = bf.intProperty(BlockRawId);
        if (!flats.empty() && flats.back().leaf.kind == kind && flats.back().rawId == f.rawId
            && flats.back().path == f.path) {
            flats.back().leaf.text += QLatin1Char('\n') + block.text();
            return;
        }
        f.leaf.text = block.text();
        f.leaf.fence = bf.stringProperty(BlockFence);
        f.leaf.info = bf.stringProperty(BlockInfo);
        break;
    }
    default:
        f.leaf.kind = Block::Paragraph;
        f.leaf.inlines = inlinesOfBlock(block);
        break;
    }
    flats.push_back(std::move(f));
}

void addTable(std::vector<Flat> &flats, QTextTable *table)
{
    Flat f;
    f.leaf.kind = Block::Table;
    const QTextBlockFormat first = table->cellAt(0, 0).firstCursorPosition().block().blockFormat();
    f.path = first.property(BlockPath).toStringList();
    for (int c = 0; c < table->columns(); ++c)
        f.leaf.aligns.push_back(Block::Align(table->cellAt(0, c).firstCursorPosition().block()
                                                 .blockFormat().intProperty(BlockAlign)));
    for (int r = 0; r < table->rows(); ++r) {
        std::vector<TableCell> row;
        for (int c = 0; c < table->columns(); ++c)
            row.push_back({inlinesOfBlock(table->cellAt(r, c).firstCursorPosition().block(), true)});
        f.leaf.rows.push_back(std::move(row));
    }
    flats.push_back(std::move(f));
}

int listIdOf(const QString &tok) { return tok.split(QLatin1Char(':')).value(1).toInt(); }

Blocks buildTree(const std::vector<Flat> &f, size_t begin, size_t end, int depth)
{
    Blocks out;
    size_t i = begin;
    while (i < end) {
        if (int(f[i].path.size()) <= depth) {
            const Block &leaf = f[i].leaf;
            const bool emptyPara = leaf.kind == Block::Paragraph && leaf.inlines.empty();
            if (!emptyPara)
                out.push_back(leaf);
            ++i;
            continue;
        }
        const QString tok = f[i].path[depth];
        if (tok.startsWith(QLatin1String("q:"))) {
            size_t j = i;
            while (j < end && int(f[j].path.size()) > depth && f[j].path[depth] == tok)
                ++j;
            Block q;
            q.kind = Block::Quote;
            q.children = buildTree(f, i, j, depth + 1);
            out.push_back(std::move(q));
            i = j;
            continue;
        }
        const int listId = listIdOf(tok);
        size_t j = i;
        while (j < end && int(f[j].path.size()) > depth && f[j].path[depth].startsWith(QLatin1String("i:"))
               && listIdOf(f[j].path[depth]) == listId)
            ++j;
        const QStringList p = tok.split(QLatin1Char(':'));
        Block list;
        list.kind = Block::List;
        list.ordered = p.value(3) == QLatin1String("1");
        list.marker = p.value(4).isEmpty() ? QLatin1Char('-') : p.value(4)[0];
        list.start = p.value(5).toInt();
        list.loose = p.value(6) == QLatin1String("1");
        for (size_t k = i; k < j;) {
            const QString itemTok = f[k].path[depth];
            size_t m = k;
            while (m < j && f[m].path[depth] == itemTok)
                ++m;
            const QStringList ip = itemTok.split(QLatin1Char(':'));
            ListItem item;
            item.isTask = ip.value(7) != QLatin1String("0");
            item.checked = ip.value(7) == QLatin1String("2");
            item.blocks = buildTree(f, k, m, depth + 1);
            list.items.push_back(std::move(item));
            k = m;
        }
        // Two lists with only an empty line between them read back as one.
        if (!out.empty() && out.back().kind == Block::List && out.back().ordered == list.ordered
            && out.back().marker == list.marker) {
            out.back().loose |= list.loose;
            std::move(list.items.begin(), list.items.end(), std::back_inserter(out.back().items));
        } else {
            out.push_back(std::move(list));
        }
        i = j;
    }
    return out;
}

} // namespace

Document documentToModel(const QTextDocument *source)
{
    std::vector<Flat> flats;
    for (auto it = source->rootFrame()->begin(); !it.atEnd(); ++it) {
        if (it.currentBlock().isValid())
            addBlock(flats, it.currentBlock());
        else if (auto *table = qobject_cast<QTextTable *>(it.currentFrame()))
            addTable(flats, table);
    }
    for (Flat &f : flats) { // a blank line ends HTML, so it has none at its edges
        if (f.leaf.kind != Block::Html || f.leaf.text.startsWith(QLatin1String("<!--")))
            continue;
        while (f.leaf.text.endsWith(QLatin1Char('\n')))
            f.leaf.text.chop(1);
        while (f.leaf.text.startsWith(QLatin1Char('\n')))
            f.leaf.text.remove(0, 1);
        if (f.leaf.text.isEmpty())
            f.leaf.kind = Block::Paragraph;
    }
    Document doc;
    doc.blocks = buildTree(flats, 0, flats.size(), 0);
    return doc;
}

// ------------------------------------------------------------- conform

namespace {

struct ListToken
{
    QStringList parts; // i:listId:itemId:ordered:delimiter:start:loose:task
    bool valid() const { return parts.size() >= 8; }
    QString listId() const { return parts.value(1); }
    QString itemId() const { return parts.value(2); }
    bool sameType(const ListToken &o) const
    {
        return parts.value(3) == o.parts.value(3) && parts.value(4) == o.parts.value(4);
    }
};

ListToken listToken(const QString &tok)
{
    ListToken t;
    if (tok.startsWith(QLatin1String("i:")))
        t.parts = tok.split(QLatin1Char(':'));
    return t;
}

int innermostItem(const QStringList &path)
{
    for (int i = path.size() - 1; i >= 0; --i)
        if (path[i].startsWith(QLatin1String("i:")))
            return i;
    return -1;
}

QStringList pathOf(const QTextBlock &b)
{
    return b.blockFormat().property(BlockPath).toStringList();
}

bool inList(const QTextBlock &b)
{
    return b.isValid() && innermostItem(pathOf(b)) >= 0;
}

void writeBlockFormat(const QTextBlock &b, const QTextBlockFormat &bf)
{
    if (b.blockFormat() != bf)
        QTextCursor(b).setBlockFormat(bf);
}

void setPath(const QTextBlock &b, const QStringList &path)
{
    QTextBlockFormat bf = b.blockFormat();
    bf.setProperty(BlockPath, path);
    writeBlockFormat(b, bf);
}

// Markdown reads two lists of the same type that touch as one list, so give
// them one identity now instead of letting the next load change the layout.
void mergeAdjacentList(const QTextBlock &prev, const QTextBlock &cur)
{
    const QStringList a = pathOf(prev), b = pathOf(cur);
    int d = 0;
    while (d < a.size() && d < b.size() && a[d] == b[d])
        ++d;
    if (d >= a.size() || d >= b.size())
        return;
    const ListToken first = listToken(a[d]), second = listToken(b[d]);
    if (!first.valid() || !second.valid() || !first.sameType(second))
        return;
    const auto same = [&](const ListToken &x, const ListToken &y) {
        return x.listId() == y.listId() && x.parts[5] == y.parts[5] && x.parts[6] == y.parts[6];
    };
    if (same(first, second))
        return;

    const auto blocksOf = [d](QTextBlock from, const QString &listId, bool forward) {
        QList<QTextBlock> out;
        for (; from.isValid(); from = forward ? from.next() : from.previous()) {
            const ListToken t = listToken(pathOf(from).value(d));
            if (!t.valid() || t.listId() != listId)
                break;
            out << from;
        }
        return out;
    };
    const QList<QTextBlock> before = blocksOf(prev, first.listId(), false);
    const QList<QTextBlock> after = blocksOf(cur, second.listId(), true);
    // The longer list keeps its identity: a one-line addition adopts it.
    const bool keepFirst = before.size() >= after.size();
    const ListToken keep = keepFirst ? first : second;
    for (const QTextBlock &block : keepFirst ? after : before) {
        QStringList path = pathOf(block);
        ListToken t = listToken(path[d]);
        for (int field : {1, 5, 6})
            t.parts[field] = keep.parts[field];
        path[d] = t.parts.join(QLatin1Char(':'));
        setPath(block, path);
    }
}

bool isCellBlock(const QTextBlock &b, QTextTable **table = nullptr, int *row = nullptr)
{
    QTextCursor c(b);
    auto *t = qobject_cast<QTextTable *>(c.currentFrame());
    if (!t)
        return false;
    if (table)
        *table = t;
    if (row)
        *row = t->cellAt(c).row();
    return true;
}

QString markerFor(const QTextBlock &block, const QStringList &path, int depth)
{
    const ListToken tok = listToken(path[depth]);
    if (tok.parts[7] == QLatin1String("2"))
        return QStringLiteral("\u2611");
    if (tok.parts[7] == QLatin1String("1"))
        return QStringLiteral("\u2610");
    if (tok.parts[3] != QLatin1String("1")) {
        int listDepth = 0;
        for (int i = 0; i <= depth; ++i)
            if (path[i].startsWith(QLatin1String("i:")))
                ++listDepth;
        return bulletGlyphForDepth(listDepth);
    }
    int index = 0;
    QString lastItem = tok.itemId();
    for (QTextBlock b = block.previous(); b.isValid(); b = b.previous()) {
        const ListToken t = listToken(pathOf(b).value(depth));
        if (!t.valid() || t.listId() != tok.listId())
            break;
        if (t.itemId() != lastItem) {
            lastItem = t.itemId();
            ++index;
        }
    }
    return QString::number(tok.parts[5].toInt() + index) + tok.parts[4];
}

int prefixLengthOf(const QTextBlock &b)
{
    int length = 0;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.charFormat().boolProperty(InlinePrefix))
            break;
        length += f.length();
    }
    return length;
}

QTextCharFormat baseFormatOf(const QTextBlock &block, const RenderStyle &style)
{
    const QTextBlockFormat bf = block.blockFormat();
    Block leaf;
    leaf.kind = Block::Kind(bf.intProperty(BlockKind));
    leaf.level = bf.intProperty(BlockLevel);
    if (leaf.kind == Block::CodeBlock || leaf.kind == Block::Html || leaf.kind == Block::Frontmatter)
        return monoCharFormat(style);
    QTextCharFormat base = baseCharFormat(leaf, style);
    QTextTable *table = nullptr;
    int row = 0;
    if (isCellBlock(block, &table, &row) && row == 0)
        setBold(base, true);
    return base;
}

void conformBlock(const QTextBlock &block, const RenderStyle &style)
{
    QTextBlockFormat bf = block.blockFormat();
    const int kind = bf.intProperty(BlockKind);
    const QStringList path = bf.property(BlockPath).toStringList();
    const bool code = kind == Block::CodeBlock || kind == Block::Html || kind == Block::Frontmatter;
    const bool cell = isCellBlock(block);
    const QTextCharFormat base = baseFormatOf(block, style);

    const int depth = innermostItem(path);
    // A quote inside a list item starts a fresh, markerless context.
    const bool marked = depth >= 0 && depth == path.size() - 1 && listToken(path[depth]).valid();
    int markerKind = MarkerNone;
    if (marked) {
        const ListToken t = listToken(path[depth]);
        markerKind = t.parts[7] != QLatin1String("0") ? MarkerTask
            : t.parts[3] == QLatin1String("1") ? MarkerNumbered : MarkerBullet;
    }

    if (!cell) {
        int groupId = 0, groupKind = GroupNone;
        deriveGroupFromPath(path, groupId, groupKind);
        bf.setProperty(BlockGroupId, groupId);
        bf.setProperty(BlockGroupKind, groupKind);
        bf.setProperty(BlockMarkerKind, markerKind);
        writeBlockFormat(block, bf);
    }

    // The list marker: present exactly on the first text block of an item,
    // including one quoted inside it (which takes no hanging indent).
    if (!cell && (kind == Block::Paragraph || kind == Block::Heading)) {
        QString want;
        if (depth >= 0 && listToken(path[depth]).valid()) {
            const ListToken t = listToken(path[depth]);
            const ListToken before = listToken(pathOf(block.previous()).value(depth));
            if (!block.previous().isValid() || !before.valid() || before.listId() != t.listId()
                || before.itemId() != t.itemId()) {
                want = markerFor(block, path, depth) + QLatin1Char('\t');
            }
        }
        const int length = prefixLengthOf(block);
        QTextCharFormat pf = base;
        pf.setProperty(InlinePrefix, true);
        if (markerKind == MarkerTask)
            pf.setForeground(Qt::transparent);
        if (block.text().left(length) != want) {
            QTextCursor c(block);
            c.setPosition(block.position() + length, QTextCursor::KeepAnchor);
            c.removeSelectedText();
            if (!want.isEmpty())
                c.insertText(want, pf);
        }
    }

    struct Fix { int from, to; QTextCharFormat format; bool remove; };
    QList<Fix> fixes;
    const int leading = prefixLengthOf(block);
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        const QTextCharFormat cf = f.charFormat();
        const int at = f.position() - block.position();
        QTextCharFormat want;
        bool remove = false;
        if (cf.boolProperty(InlinePrefix) && at < leading) {
            want = base;
            want.setProperty(InlinePrefix, true);
            if (markerKind == MarkerTask)
                want.setForeground(Qt::transparent);
        } else {
            // A marker left inside the text by a merge is not content.
            static const QRegularExpression markerLike(
                QStringLiteral("^(\\u2022|\\u25e6|\\u25aa|\\u2610|\\u2611|\\d+[.)])[ \\t]+$"));
            remove = cf.boolProperty(InlinePrefix) && markerLike.match(f.text()).hasMatch();
            want = code ? base : visualFormat(cf.property(InlineTokens).toStringList(), base, style);
        }
        if (remove || cf != want)
            fixes.append({f.position(), f.position() + f.length(), want, remove});
    }
    for (int i = fixes.size() - 1; i >= 0; --i) {
        QTextCursor c(block);
        c.setPosition(fixes[i].from);
        c.setPosition(fixes[i].to, QTextCursor::KeepAnchor);
        if (fixes[i].remove)
            c.removeSelectedText();
        else
            c.setCharFormat(fixes[i].format);
    }
    if (block.charFormat().font() != base.font()
        || block.charFormat().boolProperty(InlinePrefix))
        QTextCursor(block).setBlockCharFormat(base);
}

// A list ends where its container does. Items on both sides of a quote edge or
// of other content are separate lists, so each gets an identity of its own.
void separateLists(const QTextBlock &first, int endNumber)
{
    const auto identity = [](const QString &tok) {
        const ListToken t = listToken(tok);
        return t.valid() ? t.itemId() : tok;
    };
    QSet<QString> seen;
    QStringList aboveOld, aboveNew;
    for (QTextBlock b = first; b.isValid() && b.blockNumber() <= endNumber; b = b.next()) {
        const QStringList old = pathOf(b);
        if (old.isEmpty() && isCellBlock(b))
            continue;
        QStringList path = old;
        bool shared = true;
        for (int k = 0; k < old.size(); ++k) {
            ListToken t = listToken(old[k]);
            if (t.valid()) {
                const bool continues = shared && listToken(aboveOld.value(k)).listId() == t.listId();
                if (continues)
                    t.parts[1] = listToken(aboveNew[k]).listId();
                else if (seen.contains(t.listId()))
                    t.parts[1] = QString::number(nextGroupId());
                seen.insert(t.listId());
                path[k] = t.parts.join(QLatin1Char(':'));
            }
            shared = shared && k < aboveOld.size() && identity(aboveOld[k]) == identity(old[k]);
        }
        if (path != old)
            setPath(b, path);
        aboveOld = old;
        aboveNew = path;
    }
}

// One spacing per list, the one it has once saved: blank lines between items
// appear as soon as one item holds blocks that need a blank line between them.
void unifyLooseness(const QTextBlock &first, int endNumber)
{
    QSet<QString> loose;
    for (QTextBlock b = first; b.isValid() && b.blockNumber() <= endNumber; b = b.next()) {
        const QStringList path = pathOf(b);
        for (const QString &tok : path) {
            const ListToken t = listToken(tok);
            if (t.valid() && t.parts[6] == QLatin1String("1"))
                loose.insert(t.listId());
        }
        const QTextBlock above = b.previous();
        const ListToken item = listToken(path.value(path.size() - 1));
        if (!item.valid() || !above.isValid() || b.text().trimmed().isEmpty() || QTextCursor(b).currentTable()
            || b.begin().fragment().charFormat().boolProperty(InlinePrefix))
            continue;
        const QStringList abovePath = pathOf(above);
        if (abovePath.value(path.size() - 1) != path.last())
            continue;
        const QTextBlockFormat upper = above.blockFormat(), lower = b.blockFormat();
        const int upperKind = upper.intProperty(BlockKind), lowerKind = lower.intProperty(BlockKind);
        const bool closed = abovePath == path
            && (upperKind == Block::Heading || upperKind == Block::Divider || upperKind == Block::CodeBlock);
        const bool sameHtml = upperKind == Block::Html && lowerKind == Block::Html
            && upper.intProperty(BlockRawId) == lower.intProperty(BlockRawId);
        if (!closed && !sameHtml && (lowerKind == Block::Paragraph || lowerKind == Block::Html))
            loose.insert(item.listId());
    }
    if (loose.isEmpty())
        return;
    for (QTextBlock b = first; b.isValid() && b.blockNumber() <= endNumber; b = b.next()) {
        const QStringList old = pathOf(b);
        QStringList path = old;
        for (QString &tok : path) {
            ListToken t = listToken(tok);
            if (t.valid() && loose.contains(t.listId())) {
                t.parts[6] = QStringLiteral("1");
                tok = t.parts.join(QLatin1Char(':'));
            }
        }
        if (path != old)
            setPath(b, path);
    }
}

} // namespace

void showInStyle(const QTextBlock &block, const RenderStyle &style)
{
    const QTextCharFormat base = baseFormatOf(block, style);
    const int kind = block.blockFormat().intProperty(BlockKind);
    const bool code = kind == Block::CodeBlock || kind == Block::Html || kind == Block::Frontmatter;
    const QList<QTextLayout::FormatRange> before = block.layout()->formats();
    QList<QTextLayout::FormatRange> ranges;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        const QTextCharFormat cf = f.charFormat();
        const bool prefix = cf.boolProperty(InlinePrefix);
        QTextCharFormat want = code || prefix
            ? base : visualFormat(cf.property(InlineTokens).toStringList(), base, style);
        if (prefix && cf.hasProperty(QTextFormat::ForegroundBrush))
            want.setForeground(cf.foreground());
        if (cf.font() == want.font() && cf.foreground() == want.foreground()
            && cf.background() == want.background())
            continue;
        QTextLayout::FormatRange range;
        range.start = f.position() - block.position();
        range.length = f.length();
        range.format = want;
        range.format.setProperty(StyleOverlay, true);
        ranges.append(range);
    }
    // Text an input method is composing brings formats of its own.
    for (const QTextLayout::FormatRange &range : before)
        if (!range.format.boolProperty(StyleOverlay))
            ranges.append(range);
    if (ranges != before)
        block.layout()->setFormats(ranges);
}

void restyleEmptyLines(QTextDocument *doc, const RenderStyle &style)
{
    if (doc->isUndoAvailable() || doc->isRedoAvailable())
        return;
    const bool modified = doc->isModified(), undo = doc->isUndoRedoEnabled();
    doc->setUndoRedoEnabled(false);
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
        if (b.length() == 1)
            QTextCursor(b).setBlockCharFormat(baseFormatOf(b, style));
    doc->setUndoRedoEnabled(undo);
    doc->setModified(modified);
}

void conformRange(QTextDocument *doc, const RenderStyle &style, int from, int to)
{
    const int last = doc->characterCount() - 1;
    QTextBlock first = doc->findBlock(qBound(0, from, last));
    QTextBlock end = doc->findBlock(qBound(0, to, last));
    if (first.previous().isValid())
        first = first.previous();
    if (end.next().isValid())
        end = end.next();
    // Lists renumber and merge as a whole.
    while (first.previous().isValid() && (inList(first) || inList(first.previous())))
        first = first.previous();
    while (end.next().isValid() && (inList(end) || inList(end.next())))
        end = end.next();

    const int startNumber = first.blockNumber();
    const int endNumber = end.blockNumber();
    const auto mergeLists = [&] {
        for (QTextBlock b = doc->findBlockByNumber(startNumber); b.isValid() && b.blockNumber() <= endNumber; b = b.next())
            if (b.previous().isValid() && inList(b))
                mergeAdjacentList(b.previous(), b);
    };
    mergeLists();
    // Deleting an item's own line must not leave its children without a
    // parent: they move under the item above, or out one level.
    QHash<QString, QString> adopted;
    for (int n = startNumber; n <= endNumber; ++n) {
        const QTextBlock b = doc->findBlockByNumber(n);
        const QTextBlock prev = b.previous();
        if (prev.isValid() && QTextCursor(prev).currentTable())
            continue;
        const QStringList above = prev.blockFormat().property(BlockPath).toStringList();
        const QStringList old = b.blockFormat().property(BlockPath).toStringList();
        QStringList path = old;
        for (int k = 0; k < path.size() - 1; ++k) {
            if (!path[k].startsWith(QLatin1String("i:")))
                continue;
            if (adopted.contains(path[k]))
                path[k] = adopted.value(path[k]);
            else if (!above.contains(path[k]))
                path[k] = adopted[path[k]] = k < above.size() && above[k].startsWith(QLatin1String("i:"))
                    ? above[k] : QString();
            if (path[k].isEmpty())
                path.removeAt(k--);
        }
        if (path != old) {
            QTextBlockFormat bf = b.blockFormat();
            bf.setProperty(BlockPath, path);
            QTextCursor(b).setBlockFormat(bf);
        }
    }
    mergeLists(); // items that moved out may now touch another list
    separateLists(doc->findBlockByNumber(startNumber), endNumber);
    unifyLooseness(doc->findBlockByNumber(startNumber), endNumber);
    for (int n = startNumber; n <= endNumber; ++n)
        conformBlock(doc->findBlockByNumber(n), style);
}

namespace {

// Inline content of the block intersected with [from, to), skipping list
// marker prefixes (the reverse mapping skips them the same way). Used for
// partially selected blocks, where Word's rule drops block formatting.
Inlines inlinesOfRange(const QTextBlock &block, int from, int to)
{
    std::vector<Run> runs;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid() || f.text().isEmpty())
            continue;
        const QTextCharFormat cf = f.charFormat();
        if (cf.boolProperty(InlinePrefix))
            continue;
        const int fpos = f.position();
        const int fend = fpos + f.length();
        const int s = qMax(from, fpos);
        const int e = qMin(to, fend);
        if (e <= s)
            continue;
        addRuns(runs, f.text().mid(s - fpos, e - s), cf.property(InlineTokens).toStringList());
    }
    return buildInlines(runs, 0, runs.size(), 0);
}

} // namespace

Inlines inlinesForRange(const QTextBlock &block, int from, int to)
{
    return inlinesOfRange(block, from, to);
}

Document modelForRange(const QTextDocument *source, int from, int to)
{
    return modelForRange(source, from, to, nullptr);
}

Document modelForRange(const QTextDocument *source, int from, int to, bool *endsMidBlock)
{
    Document doc;
    if (endsMidBlock)
        *endsMidBlock = false;
    if (!source || to <= from)
        return doc;
    from = qMax(0, from);
    to = qMin(to, source->characterCount() - 1);
    if (to <= from)
        return doc;

    std::vector<Flat> flats;
    bool lastPartial = false;
    const int docEnd = source->characterCount() - 1;
    for (auto it = source->rootFrame()->begin(); !it.atEnd(); ++it) {
        if (QTextBlock block = it.currentBlock(); block.isValid()) {
            const int bpos = block.position();
            const int textEnd = bpos + block.length() - 1; // excl. separator
            if (textEnd <= from || bpos >= to)
                continue;
            // Whole paragraph: the selection covers the block including its
            // separator (the last block's separator is virtual, so its text
            // end is the document end).
            const int fullEnd = qMin(bpos + block.length(), docEnd);
            if (bpos >= from && fullEnd <= to) {
                addBlock(flats, block);
                lastPartial = false;
                continue;
            }
            // Partial block: inline fragment only, prefixes stripped.
            Inlines inl = inlinesOfRange(block, qMax(from, bpos), qMin(to, textEnd));
            if (inl.empty())
                continue;
            Flat f;
            f.leaf.kind = Block::Paragraph;
            f.leaf.inlines = std::move(inl);
            flats.push_back(std::move(f));
            lastPartial = true;
        } else if (auto *table = qobject_cast<QTextTable *>(it.currentFrame())) {
            // Qt selections are frame-atomic: a selection touching a table
            // covers the whole frame, so partial tables do not occur.
            if (table->firstPosition() >= from && table->lastPosition() <= to) {
                addTable(flats, table);
                lastPartial = false;
            }
        }
    }
    doc.blocks = buildTree(flats, 0, flats.size(), 0);
    if (endsMidBlock)
        *endsMidBlock = lastPartial && !flats.empty();
    return doc;
}

} // namespace md
