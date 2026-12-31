#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"

#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTextDocument>
#include <QTextBlock>
#include <QDir>
#include <QTextStream>
#include <cmath>

// Offscreen visual check: renders a document covering every block and inline
// type to a PNG and dumps per-block layout metrics for auditing against the
// spacing rules. Usage: visual_check <output-dir> [width] [pointSize]

namespace {

const char *kKindNames[] = {"paragraph", "heading", "codeblock", "quote",
                            "list", "divider", "table", "frontmatter", "html"};

QString docSource()
{
    return QStringLiteral(
        "# Heading One\n"
        "\n"
        "## Heading Two\n"
        "\n"
        "### Heading Three\n"
        "\n"
        "#### Heading Four\n"
        "\n"
        "##### Heading Five\n"
        "\n"
        "###### Heading Six\n"
        "\n"
        "Setext Title\n"
        "===\n"
        "\n"
        "Body paragraph with **bold**, *italic*, ***both***, ~~strike~~, `code`,\n"
        "a [link](https://example.com), an <https://auto.link> and an ![image](pic.png).\n"
        "\n"
        "Second paragraph after a hard break\\\n"
        "and after a soft\n"
        "break.\n"
        "\n"
        "- bullet one\n"
        "- bullet two\n"
        "  - nested bullet\n"
        "    - deeper bullet\n"
        "\n"
        "1. numbered one\n"
        "2. numbered two\n"
        "3. numbered three\n"
        "\n"
        "- [ ] task open\n"
        "- [x] task done\n"
        "\n"
        "Separator paragraph between lists.\n"
        "\n"
        "- loose one\n"
        "\n"
        "- loose two\n"
        "\n"
        "> quoted text\n"
        "> over two lines\n"
        ">\n"
        "> - quoted list\n"
        "> - second\n"
        ">\n"
        "> | q | table |\n"
        "> | --- | ----- |\n"
        "> | 1 | 2 |\n"
        "\n"
        "> > deeply nested quote\n"
        "\n"
        "- item with a table\n"
        "\n"
        "  | n | table |\n"
        "  | --- | ----- |\n"
        "  | 3 | 4 |\n"
        "\n"
        "```swift\n"
        "let x = 1\n"
        "let y = 2\n"
        "```\n"
        "\n"
        "    indented code\n"
        "    second line\n"
        "\n"
        "---\n"
        "\n"
        "| left | center | right |\n"
        "| :--- | :----: | ----: |\n"
        "| a | b | c |\n"
        "| longer cell | **bold** | `code` |\n"
        "\n"
        "Trailing paragraph after the table.\n");
}

QString tableSource()
{
    return QStringLiteral(
        "Before the table.\n"
        "\n"
        "| a | b |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n"
        "| 3 | 4 |\n"
        "\n"
        "After the table.\n");
}

md::RenderStyle specStyle(qreal pointSize)
{
    md::RenderStyle s = md::RenderStyle::system();
    s.body.setPointSizeF(pointSize);
    s.mono.setPointSizeF(pointSize - 1);
    return s;
}

// Paints the rendered document into a PNG and returns the image height.
int shoot(const QString &source, const QString &path, int width, const md::RenderStyle &style)
{
    QTextDocument doc;
    md::renderToDocument(md::parseDocument(source), &doc, style);
    doc.setTextWidth(width);
    const int height = int(std::ceil(doc.size().height())) + 1;
    QImage image(QSize(width, height), QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    doc.drawContents(&painter, QRectF(0, 0, width, height));
    painter.end();
    if (!image.save(path))
        QTextStream(stderr) << "failed to save" << path << "\n";
    return height;
}

void dumpMetrics(const QString &source, const md::RenderStyle &style)
{
    QTextStream out(stderr);
    QTextDocument doc;
    md::renderToDocument(md::parseDocument(source), &doc, style);
    doc.setTextWidth(800);
    out << QStringLiteral("body point size: %1\n").arg(style.body.pointSizeF());
    for (const md::DocumentLayout::Node &n : md::DocumentLayout::of(&doc)->nodes())
        out << QString::asprintf("%-11s gap=%5.1f x=%5.1f y=%6.1f w=%5.1f h=%5.1f%s | %s\n",
                                 n.kind >= 0 && n.kind <= 8 ? kKindNames[n.kind] : "?",
                                 n.gap, n.rect.x(), n.rect.y(), n.rect.width(), n.rect.height(),
                                 n.hidden ? " hidden" : "",
                                 n.table ? "" : qPrintable(n.block.text().left(40)));
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    const QString outDir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral(".");
    const int width = argc > 2 ? QString::fromLocal8Bit(argv[2]).toInt() : 800;
    const qreal pointSize = argc > 3 ? QString::fromLocal8Bit(argv[3]).toDouble() : 12.0;
    QDir().mkpath(outDir);

    const md::RenderStyle style = specStyle(pointSize);
    QTextStream out(stderr);
    const int h1 = shoot(docSource(), outDir + QStringLiteral("/all-blocks.png"), width, style);
    const int h2 = shoot(tableSource(), outDir + QStringLiteral("/table.png"), width, style);
    out << "wrote" << outDir + "/all-blocks.png" << "height" << h1 << "\n";
    out << "wrote" << outDir + "/table.png" << "height" << h2 << "\n";
    dumpMetrics(docSource(), style);
    return 0;
}
