#include "Export.h"
#include "DocumentImages.h"

#include "markdown/DocumentLayout.h"
#include "studio/StudioTheme.h"

#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QImage>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>
#include <QSet>
#include <QScopedValueRollback>
#include <QStringList>
#include <QTextCursor>
#include <QTextDocument>

#include <array>
#include <optional>
#include <utility>

namespace Export {
namespace {

constexpr qreal MarginPoints = 54; // macOS ExportPageLayout.defaultMargin

// ------------------------------------------------------------- plain text

QString inlineText(const md::Inlines &inlines)
{
    QString out;
    for (const md::Inline &in : inlines) {
        switch (in.kind) {
        case md::Inline::Text:
        case md::Inline::Code:
            out += QString(in.text).replace(QChar::LineSeparator, QLatin1Char('\n'));
            break;
        case md::Inline::Image:
            out += QStringLiteral("[Image: %1]").arg(in.text.isEmpty() ? in.url : in.text);
            break;
        case md::Inline::Link:
            out += inlineText(in.children);
            if (!in.autolink)
                out += QStringLiteral(" (%1)").arg(in.url);
            break;
        case md::Inline::SoftBreak:
            out += QLatin1Char(' ');
            break;
        case md::Inline::HardBreak:
            out += QLatin1Char('\n');
            break;
        default:
            out += inlineText(in.children);
        }
    }
    return out;
}

void paragraphBreak(QStringList &lines)
{
    if (!lines.isEmpty() && !lines.last().isEmpty())
        lines << QString();
}

void textBlocks(const md::Blocks &blocks, QStringList &lines, const QString &quote, int listLevel)
{
    for (const md::Block &b : blocks) {
        if (b.kind != md::Block::List && listLevel == 0)
            paragraphBreak(lines);
        switch (b.kind) {
        case md::Block::Paragraph:
        case md::Block::Heading:
            lines << quote + inlineText(b.inlines);
            break;
        case md::Block::CodeBlock:
        case md::Block::Html:
        case md::Block::Frontmatter: {
            QString code = b.text;
            if (code.endsWith(QLatin1Char('\n')))
                code.chop(1);
            for (const QString &line : code.split(QLatin1Char('\n')))
                lines << quote + line;
            break;
        }
        case md::Block::Quote:
            textBlocks(b.children, lines, quote + QStringLiteral("> "), 0);
            break;
        case md::Block::Divider:
            lines << QString(40, QLatin1Char('-'));
            break;
        case md::Block::Table:
            for (const auto &row : b.rows) {
                QStringList cells;
                for (const md::TableCell &cell : row)
                    cells << inlineText(cell.content);
                lines << cells.join(QLatin1Char('\t'));
            }
            break;
        case md::Block::List: {
            if (listLevel == 0)
                paragraphBreak(lines);
            int number = b.start;
            for (const md::ListItem &item : b.items) {
                const QString marker = item.isTask ? (item.checked ? QStringLiteral("[x] ") : QStringLiteral("[ ] "))
                    : b.ordered ? QStringLiteral("%1. ").arg(number++)
                                : QStringLiteral("- ");
                const QString indent = quote + QString(2 * listLevel, QLatin1Char(' '));
                QStringList body;
                textBlocks(item.blocks, body, QString(), listLevel + 1);
                lines << indent + marker + (body.isEmpty() ? QString() : body.takeFirst().trimmed());
                for (const QString &line : std::as_const(body))
                    lines << (line.isEmpty() ? line : quote + line);
            }
            break;
        }
        }
    }
}

// ------------------------------------------------------------------- Word

QString xml(const QString &s)
{
    QString out = s.toHtmlEscaped();
    // Control characters are not allowed in XML 1.0.
    out.removeIf([](QChar c) { return c.unicode() < 0x20 && c != u'\t' && c != u'\n'; });
    return out;
}

int twips(qreal points) { return qRound(points * 20); }

struct RunStyle
{
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool highlight = false;
    bool code = false;
    bool link = false;
};

struct Context
{
    int indent = 0;     // twips
    int quoteDepth = 0;
    int listLevel = -1;
    QString numbering;  // numPr for the next paragraph only
};

class Docx
{
public:
    explicit Docx(DocumentImages *images) : m_images(images) {}
    QByteArray build(const md::Document &doc, const DocumentPreferences &preferences);

private:
    QString runs(const md::Inlines &inlines, RunStyle style);
    QString picture(const md::Inline &in);
    static QString run(const QString &text, const RunStyle &style);
    void blocks(const md::Blocks &list, Context &ctx);
    void paragraph(const QString &content, Context &ctx, const QString &style = {},
                   QString properties = {});
    void table(const md::Block &b, const Context &ctx);
    void list(const md::Block &b, const Context &ctx);
    int numbering(const QString &glyph, int level, int start);

    QString m_body;
    QStringList m_links;
    DocumentImages *m_images;
    QHash<QString, int> m_pictureOf; // by address, counted from one
    QList<std::pair<QByteArray, QByteArray>> m_pictures; // format and bytes
    int m_drawings = 0;
    int m_room = 0; // twips a picture can be wide
    QStringList m_abstractNumbers;
    QStringList m_numbers;
    QHash<QString, int> m_sharedNumbers;
    int m_textWidth = 0;
    bool m_rightToLeft = false;
};

QString Docx::run(const QString &text, const RunStyle &style)
{
    QString properties;
    if (style.code)
        properties += QStringLiteral("<w:rFonts w:ascii=\"Courier New\" w:hAnsi=\"Courier New\" w:cs=\"Courier New\"/>");
    if (style.bold)
        properties += QStringLiteral("<w:b/>");
    if (style.italic)
        properties += QStringLiteral("<w:i/>");
    if (style.strike)
        properties += QStringLiteral("<w:strike/>");
    if (style.highlight)
        properties += QStringLiteral("<w:highlight w:val=\"yellow\"/>");
    if (style.link)
        properties += QStringLiteral("<w:color w:val=\"2A6FDB\"/>");
    if (style.underline || style.link)
        properties += QStringLiteral("<w:u w:val=\"single\"/>");
    if (style.code)
        properties += QStringLiteral("<w:shd w:val=\"clear\" w:fill=\"F2F2F2\"/>");
    if (!properties.isEmpty())
        properties = QStringLiteral("<w:rPr>") + properties + QStringLiteral("</w:rPr>");
    QString out;
    const QStringList pieces = QString(text).replace(QChar::LineSeparator, QLatin1Char('\n'))
                                   .split(QLatin1Char('\n'));
    for (int i = 0; i < pieces.size(); ++i)
        out += QStringLiteral("<w:r>") + properties + (i ? QStringLiteral("<w:br/>") : QString())
            + QStringLiteral("<w:t xml:space=\"preserve\">") + xml(pieces[i]) + QStringLiteral("</w:t></w:r>");
    return out;
}

QString Docx::runs(const md::Inlines &inlines, RunStyle style)
{
    QString out;
    for (const md::Inline &in : inlines) {
        RunStyle inner = style;
        switch (in.kind) {
        case md::Inline::Text:
            out += run(in.text, style);
            break;
        case md::Inline::Code:
            inner.code = true;
            out += run(in.text, inner);
            break;
        case md::Inline::Emphasis:
            inner.italic = true;
            out += runs(in.children, inner);
            break;
        case md::Inline::Strong:
            inner.bold = true;
            out += runs(in.children, inner);
            break;
        case md::Inline::Strike:
            inner.strike = true;
            out += runs(in.children, inner);
            break;
        case md::Inline::Underline:
            inner.underline = true;
            out += runs(in.children, inner);
            break;
        case md::Inline::Highlight:
            inner.highlight = true;
            out += runs(in.children, inner);
            break;
        case md::Inline::Link:
            inner.link = true;
            // In-document anchors have no bookmark to point at.
            if (in.url.startsWith(QLatin1Char('#'))) {
                out += runs(in.children, style);
                break;
            }
            m_links << in.url;
            out += QStringLiteral("<w:hyperlink r:id=\"link%1\">").arg(m_links.size())
                + runs(in.children, inner) + QStringLiteral("</w:hyperlink>");
            break;
        case md::Inline::Image:
            if (const QString drawing = picture(in); !drawing.isEmpty()) {
                out += drawing;
                break;
            }
            inner.italic = true;
            out += run(QStringLiteral("[Image: %1]").arg(in.text.isEmpty() ? in.url : in.text), inner);
            break;
        case md::Inline::SoftBreak:
            out += run(QStringLiteral(" "), style);
            break;
        case md::Inline::HardBreak:
            out += run(QStringLiteral("\n"), style);
            break;
        }
    }
    return out;
}

QString Docx::picture(const md::Inline &in)
{
    if (!m_images)
        return {};
    const md::ImageInfo info = m_images->info(in.url);
    if (info.state != md::ImageInfo::Loaded || info.size.isEmpty())
        return {};
    int number = m_pictureOf.value(in.url);
    if (number == 0) {
        QByteArray format;
        QByteArray bytes = m_images->encoded(in.url, &format);
        if (bytes.isEmpty()) {
            format = "png";
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            if (!m_images->read(in.url).save(&buffer, "PNG"))
                return {};
        }
        m_pictures.append({format, bytes});
        number = int(m_pictures.size());
        m_pictureOf.insert(in.url, number);
    }
    constexpr int emuPerPoint = 12700;
    const qreal width = qMin(info.size.width(), m_room / 20.0);
    const QString extent = QStringLiteral(" cx=\"%1\" cy=\"%2\"/>")
                               .arg(qRound(width * emuPerPoint))
                               .arg(qMax(1, qRound(width * info.size.height() / info.size.width() * emuPerPoint)));
    const QString name = QStringLiteral(" id=\"%1\" name=\"Picture %1\"").arg(++m_drawings);
    const QString main = QStringLiteral("http://schemas.openxmlformats.org/drawingml/2006/");
    return QStringLiteral("<w:r><w:drawing><wp:inline xmlns:wp=\"") + main
        + QStringLiteral("wordprocessingDrawing\" distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent") + extent
        + QStringLiteral("<wp:docPr") + name + QStringLiteral(" descr=\"") + xml(in.text)
        + QStringLiteral("\"/><a:graphic xmlns:a=\"") + main + QStringLiteral("main\"><a:graphicData uri=\"") + main
        + QStringLiteral("picture\"><pic:pic xmlns:pic=\"") + main + QStringLiteral("picture\"><pic:nvPicPr><pic:cNvPr") + name
        + QStringLiteral("/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"image%1\"/>").arg(number)
        + QStringLiteral("<a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext")
        + extent + QStringLiteral("</a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
                                  "</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>");
}

// `properties` holds pPr children that precede w:spacing and w:ind.
void Docx::paragraph(const QString &content, Context &ctx, const QString &style, QString properties)
{
    QString head;
    if (!style.isEmpty())
        head += QStringLiteral("<w:pStyle w:val=\"%1\"/>").arg(style);
    head += std::exchange(ctx.numbering, QString());
    const bool numbered = head.contains(QLatin1String("<w:numPr>"));
    if (ctx.quoteDepth > 0 && !properties.contains(QLatin1String("<w:pBdr>")))
        properties += QStringLiteral("<w:pBdr><w:left w:val=\"single\" w:sz=\"%1\" w:space=\"8\" w:color=\"999999\"/></w:pBdr>"
                                     "<w:shd w:val=\"clear\" w:fill=\"F0F0F0\"/>")
                          .arg(qMin(ctx.quoteDepth * 12, 48));
    if (ctx.indent > 0 && !numbered)
        properties += QStringLiteral("<w:ind w:left=\"%1\"/>").arg(ctx.indent);
    head += properties;
    m_body += QStringLiteral("<w:p>")
        + (head.isEmpty() ? QString() : QStringLiteral("<w:pPr>") + head + QStringLiteral("</w:pPr>"))
        + content + QStringLiteral("</w:p>");
}

int Docx::numbering(const QString &glyph, int level, int start)
{
    const bool ordered = glyph.isEmpty();
    const QString key = glyph + QLatin1Char(':') + QString::number(level);
    if (!ordered && m_sharedNumbers.contains(key))
        return m_sharedNumbers.value(key);
    const int id = int(m_numbers.size()) + 1;
    m_abstractNumbers << QStringLiteral(
        "<w:abstractNum w:abstractNumId=\"%1\"><w:lvl w:ilvl=\"%2\"><w:start w:val=\"%3\"/>"
        "<w:numFmt w:val=\"%4\"/><w:lvlText w:val=\"%5\"/><w:lvlJc w:val=\"left\"/>"
        "<w:pPr><w:ind w:left=\"%6\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>")
                             .arg(id)
                             .arg(level)
                             .arg(start)
                             .arg(ordered ? QStringLiteral("decimal") : QStringLiteral("bullet"),
                                  ordered ? QStringLiteral("%%1.").arg(level + 1) : glyph)
                             .arg(twips(18) * (level + 2));
    m_numbers << QStringLiteral("<w:num w:numId=\"%1\"><w:abstractNumId w:val=\"%1\"/></w:num>").arg(id);
    if (!ordered)
        m_sharedNumbers.insert(key, id);
    return id;
}

void Docx::list(const md::Block &b, const Context &ctx)
{
    const int level = qMin(ctx.listLevel + 1, 8);
    const int ordered = b.ordered ? numbering(QString(), level, b.start) : 0;
    static const std::array<QString, 3> bullets = {QStringLiteral("•"), QStringLiteral("◦"), QStringLiteral("▪")};
    for (const md::ListItem &item : b.items) {
        const QString glyph = item.checked ? QStringLiteral("☑") : QStringLiteral("☐");
        const int id = item.isTask ? numbering(glyph, level, 1)
            : b.ordered ? ordered
                        : numbering(bullets[size_t(level) % bullets.size()], level, 1);
        Context inner = ctx;
        inner.listLevel = level;
        inner.indent = twips(18) * (level + 2);
        inner.numbering = QStringLiteral("<w:numPr><w:ilvl w:val=\"%1\"/><w:numId w:val=\"%2\"/></w:numPr>")
                              .arg(level)
                              .arg(id);
        if (item.blocks.empty())
            paragraph(QString(), inner);
        else
            blocks(item.blocks, inner);
    }
}

void Docx::table(const md::Block &b, const Context &ctx)
{
    size_t columns = 1;
    for (const auto &row : b.rows)
        columns = qMax(columns, row.size());
    const int width = (m_textWidth - ctx.indent) / int(columns);
    const QScopedValueRollback cellRoom(m_room, qMax(20, width - 2 * 160));
    const QString border = QStringLiteral(" w:val=\"single\" w:sz=\"4\" w:color=\"B0B0B0\"/>");
    m_body += QStringLiteral("<w:tbl><w:tblPr>%1<w:tblW w:w=\"%2\" w:type=\"dxa\"/>")
                  .arg(m_rightToLeft ? QStringLiteral("<w:bidiVisual/>") : QString()).arg(width * int(columns));
    if (ctx.indent > 0)
        m_body += QStringLiteral("<w:tblInd w:w=\"%1\" w:type=\"dxa\"/>").arg(ctx.indent);
    m_body += QStringLiteral("<w:tblBorders>");
    for (const char *side : {"top", "left", "bottom", "right", "insideH", "insideV"})
        m_body += QStringLiteral("<w:") + QLatin1String(side) + border;
    m_body += QStringLiteral("</w:tblBorders><w:tblCellMar><w:top w:w=\"160\" w:type=\"dxa\"/>"
                             "<w:left w:w=\"160\" w:type=\"dxa\"/><w:bottom w:w=\"160\" w:type=\"dxa\"/>"
                             "<w:right w:w=\"160\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>");
    m_body += QStringLiteral("<w:gridCol w:w=\"%1\"/>").arg(width).repeated(int(columns));
    m_body += QStringLiteral("</w:tblGrid>");
    for (size_t r = 0; r < b.rows.size(); ++r) {
        m_body += QStringLiteral("<w:tr>");
        for (size_t c = 0; c < columns; ++c) {
            const md::Block::Align align = c < b.aligns.size() ? b.aligns[c] : md::Block::Align::None;
            const QString jc = align == md::Block::Align::Center ? QStringLiteral("<w:jc w:val=\"center\"/>")
                : align == md::Block::Align::Right ? QStringLiteral("<w:jc w:val=\"right\"/>")
                                                   : QString();
            RunStyle style;
            style.bold = r == 0;
            m_body += QStringLiteral("<w:tc><w:tcPr><w:tcW w:w=\"%1\" w:type=\"dxa\"/></w:tcPr>"
                                     "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\"/>").arg(width)
                + jc + QStringLiteral("</w:pPr>")
                + (c < b.rows[r].size() ? runs(b.rows[r][c].content, style) : QString())
                + QStringLiteral("</w:p></w:tc>");
        }
        m_body += QStringLiteral("</w:tr>");
    }
    // The paragraph keeps the gap below and stops adjacent tables merging.
    m_body += QStringLiteral("</w:tbl><w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"200\" "
                             "w:lineRule=\"exact\"/></w:pPr></w:p>");
}

void Docx::blocks(const md::Blocks &list_, Context &ctx)
{
    const QScopedValueRollback room(m_room, qMax(20, m_textWidth - ctx.indent));
    for (const md::Block &b : list_) {
        switch (b.kind) {
        case md::Block::Paragraph:
            paragraph(runs(b.inlines, {}), ctx);
            break;
        case md::Block::Heading:
            paragraph(runs(b.inlines, {}), ctx, QStringLiteral("Heading%1").arg(qBound(1, b.level, 6)));
            break;
        case md::Block::CodeBlock:
        case md::Block::Html:
        case md::Block::Frontmatter: {
            QString code = b.text;
            if (code.endsWith(QLatin1Char('\n')))
                code.chop(1);
            RunStyle style;
            style.code = true;
            paragraph(run(code, style), ctx, QStringLiteral("Code"));
            break;
        }
        case md::Block::Quote: {
            Context inner = ctx;
            ++inner.quoteDepth;
            inner.indent += twips(18);
            blocks(b.children, inner);
            ctx.numbering.clear();
            break;
        }
        case md::Block::Divider:
            paragraph(QString(), ctx, QString(),
                      QStringLiteral("<w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"A3A3A3\"/></w:pBdr>"));
            break;
        case md::Block::Table:
            table(b, ctx);
            break;
        case md::Block::List:
            list(b, ctx);
            break;
        }
    }
}

quint32 crc32(const QByteArray &data)
{
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data)
        crc = table[(crc ^ quint8(byte)) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// An uncompressed zip archive, which is all a .docx package needs.
QByteArray zip(const QList<std::pair<QByteArray, QByteArray>> &entries)
{
    QByteArray out, directory;
    const auto u16 = [](QByteArray &to, quint32 v) {
        to.append(char(v & 0xFF)).append(char((v >> 8) & 0xFF));
    };
    const auto u32 = [&u16](QByteArray &to, quint32 v) {
        u16(to, v & 0xFFFF);
        u16(to, v >> 16);
    };
    constexpr quint32 date = 0x21; // 1980-01-01: identical input, identical bytes
    for (const auto &[name, data] : entries) {
        const quint32 offset = quint32(out.size());
        QByteArray common; // fields shared by both headers, from "version needed"
        u16(common, 20);
        u16(common, 0x0800); // UTF-8 names
        u16(common, 0);      // stored
        u16(common, 0);
        u16(common, date);
        u32(common, crc32(data));
        u32(common, quint32(data.size()));
        u32(common, quint32(data.size()));
        u16(common, quint32(name.size()));
        u16(common, 0);
        u32(out, 0x04034b50);
        out += common + name + data;
        u32(directory, 0x02014b50);
        u16(directory, 20);
        directory += common;
        u16(directory, 0); // comment
        u16(directory, 0); // disk
        u16(directory, 0); // internal attributes
        u32(directory, 0); // external attributes
        u32(directory, offset);
        directory += name;
    }
    const quint32 start = quint32(out.size());
    out += directory;
    u32(out, 0x06054b50);
    u16(out, 0);
    u16(out, 0);
    u16(out, quint32(entries.size()));
    u16(out, quint32(entries.size()));
    u32(out, quint32(directory.size()));
    u32(out, start);
    u16(out, 0);
    return out;
}

QByteArray Docx::build(const md::Document &doc, const DocumentPreferences &preferences)
{
    const QSizeF page = pageSize(preferences).size(QPageSize::Point);
    m_rightToLeft = preferences.rightToLeft;
    m_textWidth = twips(page.width() - 2 * MarginPoints);
    Context ctx;
    blocks(doc.blocks, ctx);

    const QString head = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>");
    const QString w = QStringLiteral("xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"");
    const QString rel = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships");
    const QString package = QStringLiteral("http://schemas.openxmlformats.org/package/2006/");
    const QString mime = QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.");

    const QString document = head + QStringLiteral("<w:document ") + w + QStringLiteral(" xmlns:r=\"") + rel
        + QStringLiteral("\"><w:body>") + m_body
        + QStringLiteral("<w:sectPr><w:pgSz w:w=\"%1\" w:h=\"%2\"/><w:pgMar w:top=\"%3\" w:right=\"%3\" "
                         "w:bottom=\"%3\" w:left=\"%3\"/></w:sectPr></w:body></w:document>")
              .arg(twips(page.width()))
              .arg(twips(page.height()))
              .arg(twips(MarginPoints));

    const auto fonts = [](const QString &family) {
        return QStringLiteral("<w:rFonts w:ascii=\"%1\" w:hAnsi=\"%1\" w:cs=\"%1\"/>")
            .arg(family.isEmpty() ? QStringLiteral("Arial") : xml(family));
    };
    const auto halfPoints = [&preferences](qreal atDefault) {
        return qMax(2, qRound(2 * atDefault * preferences.fontSize / 12));
    };
    QString styles = head + QStringLiteral("<w:styles ") + w
        + QStringLiteral("><w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/>"
                         "<w:pPr>%1<w:spacing w:after=\"200\" w:line=\"336\" w:lineRule=\"auto\"/></w:pPr>"
                         "<w:rPr>%2<w:sz w:val=\"%3\"/></w:rPr></w:style>")
              .arg(m_rightToLeft ? QStringLiteral("<w:bidi/>") : QString(), fonts(preferences.bodyFont))
              .arg(halfPoints(12));
    const int headingPoints[] = {32, 26, 22, 18, 16, 15};
    for (int level = 1; level <= 6; ++level)
        styles += QStringLiteral("<w:style w:type=\"paragraph\" w:styleId=\"Heading%1\"><w:name w:val=\"heading %1\"/>"
                                 "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr><w:keepNext/>"
                                 "<w:spacing w:before=\"%3\" w:line=\"288\" w:lineRule=\"auto\"/><w:outlineLvl w:val=\"%4\"/></w:pPr>"
                                 "<w:rPr>%5<w:b/><w:sz w:val=\"%2\"/></w:rPr></w:style>")
                      .arg(level)
                      .arg(halfPoints(headingPoints[level - 1]))
                      .arg(twips((6 - level) * 2))
                      .arg(level - 1)
                      .arg(fonts(preferences.headingFont.isEmpty() ? preferences.bodyFont : preferences.headingFont));
    styles += QStringLiteral("<w:style w:type=\"paragraph\" w:styleId=\"Code\"><w:name w:val=\"Code\"/><w:basedOn w:val=\"Normal\"/>"
                             "<w:pPr><w:shd w:val=\"clear\" w:fill=\"F7F7F7\"/><w:bidi w:val=\"0\"/><w:spacing w:line=\"300\" w:lineRule=\"auto\"/></w:pPr>"
                             "<w:rPr><w:rFonts w:ascii=\"Courier New\" w:hAnsi=\"Courier New\" w:cs=\"Courier New\"/>"
                             "<w:sz w:val=\"%1\"/></w:rPr></w:style></w:styles>").arg(halfPoints(11));

    QString relationships = head + QStringLiteral("<Relationships xmlns=\"") + package
        + QStringLiteral("relationships\"><Relationship Id=\"styles\" Type=\"") + rel
        + QStringLiteral("/styles\" Target=\"styles.xml\"/>");
    for (int i = 0; i < m_links.size(); ++i)
        relationships += QStringLiteral("<Relationship Id=\"link%1\" Type=\"").arg(i + 1) + rel
            + QStringLiteral("/hyperlink\" Target=\"") + xml(m_links[i])
            + QStringLiteral("\" TargetMode=\"External\"/>");
    QSet<QByteArray> formats;
    for (int i = 0; i < m_pictures.size(); ++i) {
        formats.insert(m_pictures[i].first);
        relationships += QStringLiteral("<Relationship Id=\"image%1\" Type=\"").arg(i + 1) + rel
            + QStringLiteral("/image\" Target=\"media/image%1.").arg(i + 1) + QLatin1String(m_pictures[i].first)
            + QStringLiteral("\"/>");
    }
    QString types = head + QStringLiteral("<Types xmlns=\"") + package
        + QStringLiteral("content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                         "<Default Extension=\"xml\" ContentType=\"application/xml\"/>");
    for (const QByteArray &format : std::as_const(formats))
        types += QStringLiteral("<Default Extension=\"%1\" ContentType=\"image/%1\"/>").arg(QLatin1String(format));
    types += QStringLiteral("<Override PartName=\"/word/document.xml\" ContentType=\"") + mime
        + QStringLiteral("document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"") + mime
        + QStringLiteral("styles+xml\"/>");
    if (!m_numbers.isEmpty()) {
        relationships += QStringLiteral("<Relationship Id=\"numbering\" Type=\"") + rel
            + QStringLiteral("/numbering\" Target=\"numbering.xml\"/>");
        types += QStringLiteral("<Override PartName=\"/word/numbering.xml\" ContentType=\"") + mime
            + QStringLiteral("numbering+xml\"/>");
    }
    relationships += QStringLiteral("</Relationships>");
    types += QStringLiteral("</Types>");

    const QString root = head + QStringLiteral("<Relationships xmlns=\"") + package
        + QStringLiteral("relationships\"><Relationship Id=\"rId1\" Type=\"") + rel
        + QStringLiteral("/officeDocument\" Target=\"word/document.xml\"/></Relationships>");

    QList<std::pair<QByteArray, QByteArray>> entries = {
        {"[Content_Types].xml", types.toUtf8()},
        {"_rels/.rels", root.toUtf8()},
        {"word/document.xml", document.toUtf8()},
        {"word/styles.xml", styles.toUtf8()},
        {"word/_rels/document.xml.rels", relationships.toUtf8()},
    };
    if (!m_numbers.isEmpty())
        entries.append({"word/numbering.xml",
                        (head + QStringLiteral("<w:numbering ") + w + QLatin1Char('>')
                         + m_abstractNumbers.join(QString()) + m_numbers.join(QString())
                         + QStringLiteral("</w:numbering>"))
                            .toUtf8()});
    for (int i = 0; i < m_pictures.size(); ++i)
        entries.append({"word/media/image" + QByteArray::number(i + 1) + '.' + m_pictures[i].first, m_pictures[i].second});
    return zip(entries);
}

} // namespace

QPageSize pageSize(const DocumentPreferences &preferences)
{
    return QPageSize(preferences.pageFormat == DocumentPreferences::PageFormat::Letter ? QPageSize::Letter
                                                                                      : QPageSize::A4);
}

QString suffix(Format format)
{
    switch (format) {
    case Format::Word:
        return QStringLiteral("docx");
    case Format::PlainText:
        return QStringLiteral("txt");
    case Format::Pdf:
        break;
    }
    return QStringLiteral("pdf");
}

QString plainText(const md::Document &doc)
{
    QStringList lines;
    textBlocks(doc.blocks, lines, QString(), 0);
    return lines.join(QLatin1Char('\n'));
}

QByteArray word(const md::Document &doc, const DocumentPreferences &preferences, DocumentImages *images)
{
    return Docx(images).build(doc, preferences);
}

bool paintPages(const md::Document &doc, QPagedPaintDevice &device, const DocumentPreferences &preferences,
                DocumentImages *images)
{
    // Text is laid out at 96 DPI and scaled onto the device.
    constexpr qreal dpi = 96;

    QImage reference(1, 1, QImage::Format_ARGB32);
    reference.setDotsPerMeterX(qRound(dpi / 0.0254));
    reference.setDotsPerMeterY(qRound(dpi / 0.0254));

    md::RenderStyle style = md::RenderStyle::forPrint(preferences);
    style.ptToPx = dpi / 72;
    const QSizeF page = QSizeF(device.pageLayout().fullRectPoints().size()) * style.ptToPx;
    const qreal margin = MarginPoints * style.ptToPx;
    const QSizeF content(page.width() - 2 * margin, page.height() - 2 * margin);

    std::optional<PrintedImages> pictures;
    QTextDocument rendered;
    rendered.documentLayout()->setPaintDevice(&reference);
    rendered.setDocumentMargin(0);
    rendered.setDefaultFont(style.body);
    rendered.setPageSize(content);
    if (images)
        md::DocumentLayout::install(&rendered, style)->setImageSource(&pictures.emplace(*images));
    md::renderToDocument(doc, &rendered, style);
    // Text keeps clear of the page box by the layout's inset; growing the box
    // by as much puts the text itself exactly on the margins.
    const qreal inset = md::DocumentLayout::of(&rendered)->pageInset();
    const qreal pageHeight = content.height() + 2 * inset;
    rendered.setPageSize(QSizeF(content.width(), pageHeight));

    QPainter painter;
    if (!painter.begin(&device))
        return false;
    painter.scale(device.logicalDpiX() / dpi, device.logicalDpiY() / dpi);
    painter.translate(margin, margin - inset);
    const int pages = rendered.pageCount();
    for (int i = 0; i < pages; ++i) {
        if (i > 0 && !device.newPage())
            return false;
        const QRectF exposed(0, i * pageHeight, content.width(), pageHeight);
        painter.save();
        painter.translate(0, -exposed.top());
        painter.setClipRect(exposed);
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette.setColor(QPalette::Text, Qt::black);
        context.clip = exposed;
        rendered.documentLayout()->draw(&painter, context);
        painter.restore();
    }
    return painter.end();
}

bool write(const md::Document &doc, Format format, const QString &path, QString *error,
           const DocumentPreferences &preferences, DocumentImages *images)
{
    QByteArray bytes;
    switch (format) {
    case Format::Word:
        bytes = word(doc, preferences, images);
        break;
    case Format::PlainText:
        bytes = plainText(doc).toUtf8();
        break;
    case Format::Pdf: {
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        QPdfWriter writer(&buffer);
        writer.setResolution(96);
        writer.setPageSize(pageSize(preferences));
        writer.setPageMargins(QMarginsF());
        if (!paintPages(doc, writer, preferences, images)) {
            if (error)
                *error = QStringLiteral("Unable to create the PDF.");
            return false;
        }
        break;
    }
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace Export
