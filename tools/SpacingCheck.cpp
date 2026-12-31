#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QTextDocument>
#include <QTextStream>
#include <cmath>

// Spacing gate: paints every ordered pair of objects first, in the middle and
// last in a document, at several zooms, on its own and inside quotes and list
// items, and measures the pixels. The gap between two paragraphs is the
// reference: every other pair has to match it.

namespace {

struct Object
{
    const char *name;
    QString source;
    QString second; // used after itself, where the first form would merge
    int bands = 1;  // runs of painted rows
    int heading = 0;
    enum Edge { Text, Box, Quote } edge = Text;
};

const QList<Object> &objects()
{
    static const QList<Object> all = {
        {"body", "HHHH", "HHHH"},
        {"wrapped", "HHHH\\\nHHHH", "HHHH\\\nHHHH", 2},
        {"H1", "# HHHH", "# HHHH", 1, 1},
        {"H2", "## HHHH", "## HHHH", 1, 2},
        {"H3", "### HHHH", "### HHHH", 1, 3},
        {"H4", "#### HHHH", "#### HHHH", 1, 4},
        {"H5", "##### HHHH", "##### HHHH", 1, 5},
        {"H6", "###### HHHH", "###### HHHH", 1, 6},
        {"bullets", "- HHHH\n- HHHH", "* HHHH\n* HHHH", 2},
        {"loose", "- HHHH\n\n- HHHH", "* HHHH\n\n* HHHH", 2},
        {"nested", "- HHHH\n  - HHHH", "* HHHH\n  - HHHH", 2},
        {"numbers", "1. HHHH\n2. HHHH", "1) HHHH\n2) HHHH", 2},
        {"tasks", "- [ ] HHHH\n- [x] HHHH", "* [ ] HHHH\n* [x] HHHH", 2},
        {"quote", "> HHHH", "> HHHH", 1, 0, Object::Quote},
        {"code", "```\nHHHH\n```", "```\nHHHH\n```", 1, 0, Object::Box},
        {"code lines", "```js\nHHHH\n\nHHHH\n```", "```js\nHHHH\n\nHHHH\n```", 1, 0, Object::Box},
        {"html", "<div>HHHH</div>", "<div>HHHH</div>", 1, 0, Object::Box},
        {"table", "| HHHH |\n| --- |\n| HHHH |", "| HHHH |\n| --- |\n| HHHH |", 1, 0, Object::Box},
        {"divider", "***", "***", 1, 0, Object::Box},
    };
    return all;
}

struct Band
{
    int top = 0, bottom = 0, left = 0, right = 0;
};

constexpr int kWidth = 420;
constexpr int kMargin = 30;

struct Painted
{
    QList<Band> bands;
    int inkTop = -1, inkBottom = -1; // of the text itself
    int height = 0;
};

Painted paint(const QString &source, const md::RenderStyle &style, qreal zoom)
{
    const int width = qRound(kWidth * zoom);
    const auto withResolution = [&](QImage image) {
        const qreal dpm = style.ptToPx * 72.0 * zoom / 0.0254;
        image.setDotsPerMeterX(qRound(dpm));
        image.setDotsPerMeterY(qRound(dpm));
        return image;
    };
    QImage device = withResolution(QImage(1, 1, QImage::Format_RGB32));
    QTextDocument doc;
    doc.setDocumentMargin(kMargin);
    md::renderToDocument(md::parseDocument(source), &doc, style);
    doc.documentLayout()->setPaintDevice(&device);
    doc.setTextWidth(width);
    Painted out;
    out.height = qRound(doc.size().height());
    QImage image = withResolution(QImage(width, out.height, QImage::Format_RGB32));
    image.fill(Qt::white);
    QPainter painter(&image);
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, Qt::black);
    doc.documentLayout()->draw(&painter, context);
    painter.end();

    bool inside = false;
    for (int y = 0; y < image.height(); ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        int left = -1, right = -1;
        for (int x = 0; x < width; ++x) {
            if ((line[x] & 0xffffff) != 0xffffff) {
                right = x;
                // Text is black; bars and borders are not.
                if (qGray(line[x]) < 70) {
                    out.inkBottom = y;
                    if (out.inkTop < 0)
                        out.inkTop = y;
                }
                if (left < 0)
                    left = x;
            }
        }
        if (left >= 0 && !inside)
            out.bands.append({y, y, left, right});
        if (left >= 0) {
            Band &band = out.bands.last();
            band.bottom = y;
            band.left = qMin(band.left, left);
            band.right = qMax(band.right, right);
        }
        inside = left >= 0;
    }
    return out;
}

QString joined(const QStringList &sources, const QString &first, const QString &rest)
{
    QStringList lines = sources.join(QStringLiteral("\n\n")).split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i)
        lines[i] = (i == 0 ? first : rest) + lines[i];
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

class Checker
{
public:
    int failures = 0, checks = 0;

    void equal(const QString &what, int measured, int expected, int tolerance)
    {
        ++checks;
        if (qAbs(measured - expected) <= tolerance)
            return;
        ++failures;
        if (failures <= 60)
            QTextStream(stdout) << "FAIL " << what << ": " << measured << ", expected " << expected << "\n";
    }

    void bandCount(const QString &what, int measured, int expected) { equal(what + " bands", measured, expected, 0); }
};

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Checker check;
    md::RenderStyle style = md::RenderStyle::system();
    // Faint fills would do, but solid ones keep the scan simple.
    style.quoteBackground = style.codeSurface = QColor(0xdd, 0xdd, 0xdd);
    md::RenderStyle clear = style; // makes an enclosing quote invisible
    clear.quoteBackground = clear.quoteBar = Qt::white;

    const QString body = QStringLiteral("HHHH");
    for (const qreal zoom : {0.8, 1.0, 1.25, 1.5, 2.0}) {
        const int margin = qRound(kMargin * zoom);
        const int width = qRound(kWidth * zoom);
        const auto px = [&](qreal points) { return qRound(points * style.ptToPx * zoom); };
        const auto name = [&](const QString &text) { return QStringLiteral("%1x %2").arg(zoom).arg(text); };

        const Painted reference = paint(body + QStringLiteral("\n\n") + body, style, zoom);
        const int gap = reference.bands.value(1).top - reference.bands.value(0).bottom - 1;
        const int lineHeight = reference.bands.value(0).bottom - reference.bands.value(0).top + 1;
        const Painted rows = paint(QStringLiteral("- HHHH\n- HHHH"), style, zoom);
        const int rowGap = rows.bands.value(1).top - rows.bands.value(0).bottom - 1;
        QTextStream(stdout) << name(QStringLiteral("gap %1, rows %2\n").arg(gap).arg(rowGap));

        struct Context
        {
            const char *name;
            QString first, rest;
            const md::RenderStyle &style;
        };
        const Context contexts[] = {
            {"", "", "", style},
            {"in quote: ", "> ", "> ", clear},
            {"in item: ", "  ", "  ", style},
        };
        for (const Context &context : contexts) {
            const bool nested = context.name[0];
            const bool item = context.first == QLatin1String("  ");
            for (const Object &a : objects()) {
                for (const Object &b : objects()) {
                    if (nested && (a.edge == Object::Quote || b.edge == Object::Quote))
                        continue;
                    const QString second = &a == &b ? b.second : b.source;
                    const int expected = gap + (b.heading && qstrcmp(a.name, "divider") != 0
                                                    ? px(style.headingEmphasis(b.heading)) : 0);
                    for (const bool middle : {false, true}) {
                        QStringList sources{a.source, second};
                        if (middle)
                            sources = {body, a.source, second, body};
                        QString source = joined(sources, context.first, context.rest);
                        if (item)
                            source = QStringLiteral("- HHHH\n\n") + source;
                        const Painted p = paint(source, context.style, zoom);
                        const QString what = name(QLatin1String(context.name) + QLatin1String(a.name)
                                                  + QStringLiteral(" > ") + QLatin1String(b.name)
                                                  + (middle ? QStringLiteral(" (middle)") : QString()));
                        const int lead = (middle ? 1 : 0) + (item ? 1 : 0);
                        const int total = lead + a.bands + b.bands + (middle ? 1 : 0);
                        check.bandCount(what, int(p.bands.size()), total);
                        if (p.bands.size() != total)
                            continue;
                        const auto between = [&](int upper) {
                            return p.bands[upper + 1].top - p.bands[upper].bottom - 1;
                        };
                        // Glyph edges land within a pixel of their metrics.
                        // Checkboxes and the "1)" marker reach a little further.
                        const auto reach = [&](const Object &o, bool isSecond) {
                            if (qstrcmp(o.name, "tasks") == 0)
                                return 1 + px(0.75);
                            return isSecond && &a == &b && qstrcmp(o.name, "numbers") == 0 ? px(3) : 1;
                        };
                        const int below = reach(b, true), above = reach(a, false);
                        check.equal(what, between(lead + a.bands - 1), expected,
                                    qMax(1, (above > 1 ? above : 0) + (reach(b, false) > 1 ? reach(b, false) : 0)));
                        if (middle)
                            check.equal(what + QStringLiteral(" below"), between(total - 2), gap, below);
                        if (nested)
                            continue;
                        check.equal(what + QStringLiteral(" top margin"), p.bands.first().top, margin, above);
                        // Below a closing table there is one more line to type on.
                        const bool table = !middle && qstrcmp(b.name, "table") == 0;
                        check.equal(what + QStringLiteral(" bottom margin"),
                                    p.height - 1 - p.bands.last().bottom,
                                    margin + (table ? gap + lineHeight : 0), table ? 2 : below);
                        const Band &first = p.bands[lead];
                        check.equal(what + QStringLiteral(" left"), first.left, margin,
                                    a.edge == Object::Box ? 0 : px(3));
                        if (a.edge != Object::Text)
                            check.equal(what + QStringLiteral(" right"), first.right, width - margin - 1, 0);
                    }
                }
            }
        }

        // Boxes keep the same space above and below their text.
        for (const char *source : {"> HHHH", "> HHHH\n>\n> HHHH", "> > HHHH", "```\nHHHH\n```", "```\nHHHH\nHHHH\n```",
                                   "| HHHH |\n| --- |\n| HHHH |"}) {
            const Painted p = paint(QString::fromLatin1(source), style, zoom);
            const QString what = name(QStringLiteral("padding of ") + QString::fromLatin1(source).replace(QLatin1Char('\n'), QLatin1Char('/')));
            if (p.bands.isEmpty() || p.inkTop < 0)
                check.equal(what, 0, 1, 0);
            else
                check.equal(what, p.inkTop - p.bands.first().top, p.bands.first().bottom - p.inkBottom, 1);
        }

        // Rows of one tight list, whatever their markers.
        for (const char *source : {"- HHHH\n- HHHH\n- HHHH", "1. HHHH\n2. HHHH\n3. HHHH",
                                   "- [ ] HHHH\n- [x] HHHH\n- [ ] HHHH", "- HHHH\n  - HHHH\n    - HHHH",
                                   "1. HHHH\n   - HHHH\n2. HHHH", "- [ ] HHHH\n  1. HHHH\n- [ ] HHHH"}) {
            const Painted p = paint(QString::fromLatin1(source), style, zoom);
            const QString what = name(QString::fromLatin1(source).replace(QLatin1Char('\n'), QLatin1Char('/')));
            check.bandCount(what, int(p.bands.size()), 3);
            for (int i = 1; i < p.bands.size(); ++i)
                check.equal(what, p.bands[i].top - p.bands[i - 1].bottom - 1, rowGap,
                            qstrncmp(source, "- [", 3) == 0 ? 2 * qMax(1, px(0.75)) : 1);
        }

        // Item text shares one column across kinds of list.
        const auto textLeft = [&](const char *source) {
            QTextDocument doc;
            QImage device(1, 1, QImage::Format_RGB32);
            device.setDotsPerMeterX(qRound(style.ptToPx * 72.0 * zoom / 0.0254));
            device.setDotsPerMeterY(device.dotsPerMeterX());
            md::renderToDocument(md::parseDocument(QString::fromLatin1(source)), &doc, style);
            doc.documentLayout()->setPaintDevice(&device);
            doc.setTextWidth(width);
            doc.size();
            const QTextBlock block = doc.begin();
            return qRound(block.layout()->lineAt(0).cursorToX(int(block.text().indexOf(QLatin1Char('H')))));
        };
        for (const char *source : {"1. HHHH", "42. HHHH", "- [ ] HHHH", "- [x] HHHH"})
            check.equal(name(QStringLiteral("text column of ") + QLatin1String(source)), textLeft(source),
                        textLeft("- HHHH"), 0);
    }

    QTextStream(stdout) << check.checks << " checks, " << check.failures << " failures\n";
    return check.failures == 0 ? 0 : 1;
}
