#include "Serializer.h"

#include "Parser.h"

#include <QRegularExpression>
#include <QStringList>

namespace md {
namespace {

struct Ctx
{
    bool inLink = false;
    bool inTable = false;
    bool oneLine = false;
    bool escapeFinalEquals = false;
};

bool isAsciiPunct(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 33 && u <= 47) || (u >= 58 && u <= 64) || (u >= 91 && u <= 96)
        || (u >= 123 && u <= 126);
}

// Escapes only what would change meaning when the text is parsed again, so
// ordinary prose such as "snake_case" or "2 * 3" is written back untouched.
QString escapeText(const QString &t, const Ctx &ctx)
{
    QString out;
    for (int i = 0; i < t.size(); ++i) {
        const QChar c = t[i];
        const QChar prev = i > 0 ? t[i - 1] : QLatin1Char('.');
        const QChar next = i + 1 < t.size() ? t[i + 1] : QLatin1Char('.');
        switch (c.unicode()) {
        case '\\':
            out += (i + 1 == t.size() || isAsciiPunct(next)) ? QStringLiteral("\\\\") : QStringLiteral("\\");
            break;
        case '*':
            out += (prev.isSpace() && next.isSpace()) ? QStringLiteral("*") : QStringLiteral("\\*");
            break;
        case '_':
            out += ((prev.isLetterOrNumber() && next.isLetterOrNumber()) || (prev.isSpace() && next.isSpace()))
                ? QStringLiteral("_") : QStringLiteral("\\_");
            break;
        case '`':
            out += QStringLiteral("\\`");
            break;
        case '~':
            out += (prev == QLatin1Char('~') || next == QLatin1Char('~')) ? QStringLiteral("\\~") : QStringLiteral("~");
            break;
        case '=':
            out += (prev == QLatin1Char('=') || next == QLatin1Char('=')
                    || (ctx.escapeFinalEquals && i + 1 == t.size()))
                ? QStringLiteral("\\=") : QStringLiteral("=");
            break;
        case '[': {
            const int close = t.indexOf(QLatin1Char(']'), i);
            const bool linkLike = close > 0 && close + 1 < t.size() && t[close + 1] == QLatin1Char('(');
            out += (ctx.inLink || linkLike) ? QStringLiteral("\\[") : QStringLiteral("[");
            break;
        }
        case ']':
            out += ctx.inLink ? QStringLiteral("\\]") : QStringLiteral("]");
            break;
        case '<':
            // Typed tags stay literal instead of reading back as underline.
            out += (QStringView(t).mid(i).startsWith(QLatin1String("<u>"))
                    && t.indexOf(QLatin1String("</u>"), i + 3) >= 0)
                ? QStringLiteral("\\<") : QStringLiteral("<");
            break;
        case '|':
            out += ctx.inTable ? QStringLiteral("\\|") : QStringLiteral("|");
            break;
        default:
            out += c;
        }
    }
    return out;
}

QString formatDestination(const QString &url, const QString &title)
{
    bool needsAngle = url.isEmpty();
    int depth = 0;
    for (const QChar c : url) {
        if (c.isSpace())
            needsAngle = true;
        if (c == QLatin1Char('('))
            ++depth;
        if (c == QLatin1Char(')') && --depth < 0)
            needsAngle = true;
    }
    if (depth != 0)
        needsAngle = true;
    QString out = needsAngle ? QLatin1Char('<') + url + QLatin1Char('>') : url;
    if (!title.isEmpty()) {
        QString t = title;
        t.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
        out += QStringLiteral(" \"") + t + QLatin1Char('"');
    }
    return out;
}

QString inlinesToString(const Inlines &inlines, Ctx ctx);

QString plainText(const Inlines &inlines)
{
    QString s;
    for (const Inline &in : inlines)
        s += in.kind == Inline::Text || in.kind == Inline::Code ? in.text : plainText(in.children);
    return s;
}

QString inlineToString(const Inline &in, const Ctx &ctx)
{
    switch (in.kind) {
    case Inline::Text:
        return escapeText(in.text, ctx);
    case Inline::Code: {
        int longest = 0;
        for (int i = 0, run = 0; i <= in.text.size(); ++i) {
            if (i < in.text.size() && in.text[i] == QLatin1Char('`')) {
                longest = qMax(longest, ++run);
            } else {
                run = 0;
            }
        }
        const QString ticks(longest + 1, QLatin1Char('`'));
        QString body = in.text;
        const bool pad = body.startsWith(QLatin1Char('`')) || body.endsWith(QLatin1Char('`'))
            || (body.startsWith(QLatin1Char(' ')) && body.endsWith(QLatin1Char(' ')) && !body.trimmed().isEmpty());
        if (pad)
            body = QLatin1Char(' ') + body + QLatin1Char(' ');
        if (ctx.inTable)
            body.replace(QLatin1Char('|'), QStringLiteral("\\|"));
        return ticks + body + ticks;
    }
    case Inline::Emphasis:
    case Inline::Strong:
    case Inline::Strike: {
        const QString mark = in.kind == Inline::Strike ? QStringLiteral("~~")
            : QString(in.kind == Inline::Strong ? 2 : 1, in.text.isEmpty() ? QLatin1Char('*') : in.text[0]);
        QString inner = inlinesToString(in.children, ctx);
        // Delimiters only bind to non-space neighbours, so push edge spaces outside.
        int lead = 0, trail = 0;
        while (lead < inner.size() && inner[lead].isSpace())
            ++lead;
        while (trail < inner.size() - lead && inner[inner.size() - 1 - trail].isSpace())
            ++trail;
        const QString core = inner.mid(lead, inner.size() - lead - trail);
        if (core.isEmpty())
            return inner;
        return inner.left(lead) + mark + core + mark + inner.right(trail);
    }
    case Inline::Underline: {
        const QString inner = inlinesToString(in.children, ctx);
        return inner.isEmpty() ? inner
                               : QStringLiteral("<u>") + inner + QStringLiteral("</u>");
    }
    case Inline::Highlight: {
        Ctx innerCtx = ctx;
        innerCtx.escapeFinalEquals = true;
        const QString inner = inlinesToString(in.children, innerCtx);
        return inner.isEmpty() ? inner : QStringLiteral("==") + inner + QStringLiteral("==");
    }
    case Inline::Link: {
        if (in.autolink)
            return QLatin1Char('<') + plainText(in.children) + QLatin1Char('>');
        Ctx inner = ctx;
        inner.inLink = true;
        return QLatin1Char('[') + inlinesToString(in.children, inner) + QStringLiteral("](")
            + formatDestination(in.url, in.title) + QLatin1Char(')');
    }
    case Inline::Image: {
        Ctx inner = ctx;
        inner.inLink = true;
        return QStringLiteral("![") + escapeText(in.text, inner) + QStringLiteral("](")
            + formatDestination(in.url, in.title) + QLatin1Char(')');
    }
    case Inline::SoftBreak:
        return ctx.inTable || ctx.oneLine ? QStringLiteral(" ") : QStringLiteral("\n");
    case Inline::HardBreak:
        // A literal newline would end the table row or the heading.
        if (ctx.inTable || ctx.oneLine)
            return QStringLiteral("<br>");
        return in.text == QLatin1String("\\") ? QStringLiteral("\\\n") : QStringLiteral("  \n");
    }
    return {};
}

QString inlinesToString(const Inlines &inlines, Ctx ctx)
{
    QString out;
    for (size_t i = 0; i < inlines.size(); ++i) {
        Ctx current = ctx;
        current.escapeFinalEquals = (ctx.escapeFinalEquals && i + 1 == inlines.size())
            || (i + 1 < inlines.size() && inlines[i + 1].kind == Inline::Highlight);
        out += inlineToString(inlines[i], current);
    }
    return out;
}

// Stops a paragraph line from being read back as a different block.
QString escapeLineStarts(const QString &text)
{
    static const QRegularExpression hashes(QStringLiteral("^(#{1,6})(\\s|$)"));
    static const QRegularExpression bullet(QStringLiteral("^([-+])(\\s|$)"));
    static const QRegularExpression ordered(QStringLiteral("^(\\d{1,9})([.)])(\\s|$)"));
    static const QRegularExpression rule(QStringLiteral("^(?:-+|=+|(?:-[ \\t]*){3,}|(?:_[ \\t]*){3,})[ \\t]*$"));
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &l : lines) {
        if (l.startsWith(QLatin1Char('>')) || l.startsWith(QStringLiteral("~~~"))
            || hashes.match(l).hasMatch() || bullet.match(l).hasMatch() || rule.match(l).hasMatch()) {
            l.prepend(QLatin1Char('\\'));
        } else if (const auto m = ordered.match(l); m.hasMatch()) {
            l.insert(m.capturedEnd(1), QLatin1Char('\\'));
        } else if (startsHtmlBlock(l)) {
            // Raw HTML at the start of a line would be taken for an HTML block.
            l.prepend(QLatin1Char('\\'));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString blocksToString(const Blocks &blocks, const QString &separator);
QString blockToString(const Block &b);

QString tableToString(const Block &b)
{
    auto row = [&](const std::vector<TableCell> &cells) {
        QString s = QStringLiteral("|");
        for (const TableCell &c : cells) {
            Ctx ctx;
            ctx.inTable = true;
            const QString text = inlinesToString(c.content, ctx).trimmed();
            s += text.isEmpty() ? QStringLiteral("  |") : QLatin1Char(' ') + text + QStringLiteral(" |");
        }
        return s;
    };
    QString sep = QStringLiteral("|");
    for (const Block::Align a : b.aligns) {
        switch (a) {
        case Block::Align::Left: sep += QStringLiteral(" :--- |"); break;
        case Block::Align::Center: sep += QStringLiteral(" :---: |"); break;
        case Block::Align::Right: sep += QStringLiteral(" ---: |"); break;
        default: sep += QStringLiteral(" --- |");
        }
    }
    QStringList lines;
    for (size_t r = 0; r < b.rows.size(); ++r) {
        lines << row(b.rows[r]);
        if (r == 0)
            lines << sep;
    }
    return lines.join(QLatin1Char('\n'));
}

// Some blocks run into the next one when no blank line separates them: text
// after a table becomes a row, a divider after text a heading.
bool needsBlankLine(const Block &upper, const Block &lower)
{
    if (lower.kind == Block::List && upper.kind == Block::Paragraph)
        return false; // see blocksToString
    const Blocks read = parseDocument(blockToString(upper) + QLatin1Char('\n') + blockToString(lower), false).blocks;
    return read.size() != 2 || read[0].kind != upper.kind || read[1].kind != lower.kind;
}

QString listToString(const Block &b)
{
    bool loose = b.loose;
    for (const ListItem &item : b.items)
        for (size_t i = 1; !loose && i < item.blocks.size(); ++i)
            loose = needsBlankLine(item.blocks[i - 1], item.blocks[i]);
    QStringList items;
    for (size_t idx = 0; idx < b.items.size(); ++idx) {
        const ListItem &item = b.items[idx];
        const QString marker = b.ordered ? QString::number(b.start + int(idx)) + b.marker + QLatin1Char(' ')
                                         : QString(b.marker) + QLatin1Char(' ');
        const QString task = item.isTask ? (item.checked ? QStringLiteral("[x] ") : QStringLiteral("[ ] "))
                                         : QString();
        Blocks blocks = item.blocks;
        // "- ---" would read back as one long divider.
        if (!b.ordered && !item.isTask && !blocks.empty() && blocks[0].kind == Block::Divider
            && (blocks[0].text.isEmpty() ? QLatin1Char('-') : blocks[0].text[0]) == b.marker)
            blocks[0].text = b.marker == QLatin1Char('-') ? QStringLiteral("***") : QStringLiteral("---");
        QString body = blocksToString(blocks, loose ? QStringLiteral("\n\n") : QStringLiteral("\n"));
        if (body.isEmpty()) {
            items << (marker + task).trimmed();
            continue;
        }
        body.prepend(task);
        const QStringList lines = body.split(QLatin1Char('\n'));
        QStringList out;
        for (int i = 0; i < lines.size(); ++i) {
            if (i == 0)
                out << (lines[i].isEmpty() ? marker.trimmed() : marker + lines[i]);
            else
                out << (lines[i].isEmpty() ? QString() : QString(marker.size(), QLatin1Char(' ')) + lines[i]);
        }
        items << out.join(QLatin1Char('\n'));
    }
    return items.join(loose ? QStringLiteral("\n\n") : QStringLiteral("\n"));
}

QString blockToString(const Block &b)
{
    switch (b.kind) {
    case Block::Paragraph:
        return escapeLineStarts(inlinesToString(b.inlines, {}));
    case Block::Heading: {
        Ctx ctx;
        ctx.oneLine = !b.setext;
        QString text = inlinesToString(b.inlines, ctx);
        if (b.setext)
            return escapeLineStarts(text).replace(QRegularExpression(QStringLiteral("^\\\\(?=[-=])")), QString())
                + QLatin1Char('\n') + (b.level == 1 ? QStringLiteral("===") : QStringLiteral("---"));
        static const QRegularExpression trailingHash(QStringLiteral("(\\s)(#+)$"));
        if (const auto m = trailingHash.match(text); m.hasMatch())
            text.insert(m.capturedStart(2), QLatin1Char('\\'));
        return QString(b.level, QLatin1Char('#')) + (text.isEmpty() ? QString() : QLatin1Char(' ') + text);
    }
    case Block::CodeBlock: {
        if (b.fence.isEmpty()) {
            QStringList lines = b.text.split(QLatin1Char('\n'));
            for (QString &l : lines)
                l = l.isEmpty() ? l : QStringLiteral("    ") + l;
            return lines.join(QLatin1Char('\n'));
        }
        const QChar fenceChar = b.fence[0];
        int len = qMax(3, int(b.fence.size()));
        for (const QString &line : b.text.split(QLatin1Char('\n'))) {
            const QString t = line.trimmed();
            int run = 0;
            while (run < t.size() && t[run] == fenceChar)
                ++run;
            if (run >= len && run == t.size())
                len = run + 1;
        }
        const QString fence(len, fenceChar);
        QString out = fence + b.info + QLatin1Char('\n');
        if (!b.text.isEmpty())
            out += b.text + QLatin1Char('\n');
        return out + fence;
    }
    case Block::Quote: {
        const QString inner = blocksToString(b.children, QStringLiteral("\n\n"));
        if (inner.isEmpty())
            return QStringLiteral(">");
        QStringList out;
        for (const QString &l : inner.split(QLatin1Char('\n')))
            out << (l.isEmpty() ? QStringLiteral(">") : QStringLiteral("> ") + l);
        return out.join(QLatin1Char('\n'));
    }
    case Block::List:
        return listToString(b);
    case Block::Divider:
        return b.text.isEmpty() ? QStringLiteral("---") : b.text;
    case Block::Table:
        return tableToString(b);
    case Block::Frontmatter:
        return QStringLiteral("---\n") + (b.text.isEmpty() ? QString() : b.text + QLatin1Char('\n')) + QStringLiteral("---");
    case Block::Html:
        return b.text;
    }
    return {};
}

QString blocksToString(const Blocks &blocks, const QString &separator)
{
    QStringList parts;
    for (size_t i = 0; i < blocks.size(); ++i) {
        Block b = blocks[i];
        // An empty item cannot follow paragraph text directly: its marker
        // would read back as a heading underline, so it is not written.
        if (b.kind == Block::List && separator == QLatin1String("\n") && i > 0
            && blocks[i - 1].kind == Block::Paragraph) {
            while (!b.items.empty() && !b.items.front().isTask && b.items.front().blocks.empty())
                b.items.erase(b.items.begin());
            if (b.items.empty())
                continue;
        }
        parts << blockToString(b);
    }
    return parts.join(separator);
}

} // namespace

QString serializeInlines(const Inlines &inlines, bool inTable)
{
    Ctx ctx;
    ctx.inTable = inTable;
    return inlinesToString(inlines, ctx);
}

QString serializeDocument(const Document &doc)
{
    QString body = blocksToString(doc.blocks, QStringLiteral("\n\n"));
    // A leading "---" divider with another one below would read back as frontmatter.
    if (!doc.blocks.empty() && doc.blocks.front().kind == Block::Divider
        && body.startsWith(QLatin1String("---\n"))
        && parseDocument(body, true).blocks.front().kind == Block::Frontmatter)
        body.replace(0, 3, QStringLiteral("***"));
    return body.isEmpty() ? body : body + QLatin1Char('\n');
}

} // namespace md
