#include "Export.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QTextDocument>

using namespace md;

namespace {
QString reserialize(const QString &src)
{
    return serializeDocument(parseDocument(src));
}
} // namespace

class MarkdownTest : public QObject
{
    Q_OBJECT

private slots:
    // Canonical documents must come back byte for byte.
    void roundTrip_data()
    {
        QTest::addColumn<QString>("source");
        const auto row = [](const char *name, const char *src) {
            QTest::newRow(name) << QString::fromUtf8(src);
        };
        row("heading+inline", "# Title\n\nHello **bold** and *italic* and ~~gone~~.\n");
        row("heading levels", "# One\n\n## Two\n\n###### Six\n");
        row("setext", "Title\n===\n\nSub\n---\n");
        row("underscore emphasis", "_em_ and __strong__ and ***both***\n");
        row("bullets", "- a\n- b\n  - nested\n    - deeper\n- c\n");
        row("star bullets", "* a\n* b\n");
        row("ordered", "1. a\n2. b\n3. c\n");
        row("ordered start", "5. five\n6. six\n");
        row("paren ordered", "1) a\n2) b\n");
        row("tasks", "- [ ] todo\n- [x] done\n");
        row("loose list", "- a\n\n- b\n");
        row("list with blocks", "- para\n\n  second para\n\n  ```\n  code\n  ```\n");
        row("quote", "> quote\n>\n> more\n");
        row("nested quote", "> > deep\n>\n> back\n");
        row("quote with list", "> - a\n> - b\n");
        row("fenced code", "```swift\nlet x = 1\n\nlet y = 2\n```\n");
        row("tilde fence", "~~~\nplain\n~~~\n");
        row("empty fence", "```\n```\n");
        row("long fence", "````\n```\ninner\n```\n````\n");
        row("indented code", "    indented\n\n    more\n");
        row("table", "| a | b |\n| --- | :---: |\n| 1 | 2 |\n");
        row("table aligns", "| l | c | r |\n| :--- | :---: | ---: |\n| 1 | 2 | 3 |\n");
        row("table inline", "| a | b |\n| --- | --- |\n| **x** | `y` |\n");
        row("dividers", "---\n\n***\n\n___\n");
        row("frontmatter", "---\ntitle: x\n---\n\n# H\n");
        row("link", "[text](https://example.com \"Title\")\n");
        row("link plain", "See [docs](https://example.com/a_b) now.\n");
        row("image", "![alt text](img.png)\n");
        row("autolink", "<https://example.org>\n");
        row("code span", "Use `code` and ``a ` b`` here.\n");
        row("underline", "<u>under **bold**</u> and **<u>both</u>** done\n");
        row("underline literal", "\\<u>typed</u> tags, a lone <u> and <ins>x</ins>\n");
        row("highlight", "A ==highlighted **word**== and `==code==`.\n");
        row("highlight literal", "\\=\\=literal\\=\\= and a = b\n");
        row("highlight with code", "==a `==` b==\n");
        row("highlight table", "| Header |\n| --- |\n| ==value== |\n");
        row("highlight equals boundaries", "\\===word== and ==end\\===\n");
        row("prose untouched", "snake_case and 2 * 3 and a [b] c and 5 < 6\n");
        row("soft break", "line one\nline two\n");
        row("hard break backslash", "line one\\\nline two\n");
        row("hard break spaces", "line one  \nline two\n");
        row("escapes", "\\*not italic\\* and \\_not emphasis\\_\n");
        row("escaped block starts", "\\# not heading\n\n\\- not list\n\n1\\. not list\n\n\\> not quote\n");
        row("html block", "<div>\nraw\n</div>\n");
        row("html comment", "<!-- note -->\n");
        row("mixed", "# T\n\npara\n\n- a\n- b\n\n> q\n\n```\nc\n```\n\n---\n");
    }
    void roundTrip()
    {
        QFETCH(QString, source);
        QCOMPARE(reserialize(source), source);
    }

    // The rendered QTextDocument must reverse to the same Markdown.
    void renderRoundTrip_data() { roundTrip_data(); }
    void renderRoundTrip()
    {
        QFETCH(QString, source);
        QTextDocument doc;
        renderToDocument(parseDocument(source), &doc, RenderStyle::system());
        QCOMPARE(serializeDocument(documentToModel(&doc)), source);
    }

    // Non-canonical input is normalised once and then stays put.
    void normalises_data()
    {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("expected");
        QTest::newRow("blank lines") << "a\n\n\n\nb" << "a\n\nb\n";
        QTest::newRow("crlf") << "a\r\n\r\nb\r\n" << "a\n\nb\n";
        QTest::newRow("atx closing") << "## Title ##\n" << "## Title\n";
        QTest::newRow("table padding") << "|a|b|\n|-|-|\n|1|2|\n"
                                       << "| a | b |\n| --- | --- |\n| 1 | 2 |\n";
        QTest::newRow("tab indent") << "-\ta\n" << "- a\n";
        QTest::newRow("lazy quote") << "> a\nb\n" << "> a\n> b\n";
        QTest::newRow("trailing spaces") << "a   \n" << "a\n";
        QTest::newRow("no final newline") << "# T" << "# T\n";
        QTest::newRow("ordered renumber") << "1. a\n1. b\n" << "1. a\n2. b\n";
        QTest::newRow("bold edge space") << "** a**\n" << "\\*\\* a\\*\\*\n";
    }
    void normalises()
    {
        QFETCH(QString, source);
        QFETCH(QString, expected);
        const QString once = reserialize(source);
        QCOMPARE(once, expected);
        QCOMPARE(reserialize(once), once);
    }

    void structure()
    {
        const Document d = parseDocument("# T\n\n- a\n  - b\n- [x] c\n\n| h |\n| - |\n| v |\n");
        QCOMPARE(d.blocks.size(), size_t(3));
        QCOMPARE(d.blocks[0].kind, Block::Heading);
        QCOMPARE(d.blocks[0].level, 1);

        const Block &list = d.blocks[1];
        QCOMPARE(list.kind, Block::List);
        QCOMPARE(list.items.size(), size_t(2));
        QCOMPARE(list.items[0].blocks.size(), size_t(2));
        QCOMPARE(list.items[0].blocks[1].kind, Block::List);
        QVERIFY(list.items[1].isTask && list.items[1].checked);

        QCOMPARE(d.blocks[2].kind, Block::Table);
        QCOMPARE(d.blocks[2].rows.size(), size_t(2));
    }

    void inlineStructure()
    {
        const Inlines in = parseInlines("a **b *c*** `d` [e](u)");
        QCOMPARE(in[0].kind, Inline::Text);
        QCOMPARE(in[1].kind, Inline::Strong);
        QCOMPARE(in[1].children[1].kind, Inline::Emphasis);
        QCOMPARE(in[3].kind, Inline::Code);
        QCOMPARE(in[5].kind, Inline::Link);
        QCOMPARE(in[5].url, QStringLiteral("u"));
    }

    void intrawordUnderscoreIsLiteral()
    {
        const Inlines in = parseInlines("snake_case_name");
        QCOMPARE(in.size(), size_t(1));
        QCOMPARE(in[0].kind, Inline::Text);
    }

    void unterminatedFenceRunsToEnd()
    {
        const Document d = parseDocument("```\ncode\nmore\n");
        QCOMPARE(d.blocks.size(), size_t(1));
        QCOMPARE(d.blocks[0].text, QStringLiteral("code\nmore"));
    }

    void frontmatterOnlyAtStart()
    {
        QCOMPARE(parseDocument("para\n\n---\na: b\n---\n").blocks[1].kind, Block::Divider);
        QCOMPARE(parseDocument("---\na: b\n---\n", false).blocks[0].kind, Block::Divider);
    }
    void exportsReadableTextAndDocuments()
    {
        const Document doc = parseDocument(QStringLiteral(
            "# Title\n\n**Bold** <u>under</u> [site](https://example.com/?a=1&b=2)\n\n"
            "3. three\n4. four\n   - [x] done\n\n> quoted\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\n---\n"));
        QCOMPARE(Export::plainText(doc),
                 QStringLiteral("Title\n\nBold under site (https://example.com/?a=1&b=2)\n\n"
                                "3. three\n4. four\n  [x] done\n\n> quoted\n\na\tb\n1\t2\n\n")
                     + QString(40, QLatin1Char('-')));

        QTemporaryDir dir;
        QString error;
        for (const Export::Format format : {Export::Format::Word, Export::Format::Pdf}) {
            const QString path = dir.filePath(QStringLiteral("out.") + Export::suffix(format));
            QVERIFY2(Export::write(doc, format, path, &error), qPrintable(error));
        }
        QFile pdf(dir.filePath(QStringLiteral("out.pdf")));
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QVERIFY(pdf.read(5) == "%PDF-");
    }

    void highlightParsingAndExport()
    {
        const Document doc = parseDocument(QStringLiteral("One ==highlight== end\n"));
        QCOMPARE(doc.blocks.size(), size_t(1));
        QCOMPARE(doc.blocks[0].inlines.size(), size_t(3));
        QCOMPARE(doc.blocks[0].inlines[1].children[0].text, QStringLiteral("highlight"));
        QVERIFY(Export::word(doc).contains("<w:highlight w:val=\"yellow\"/>"));
        QCOMPARE(Export::plainText(doc), QStringLiteral("One highlight end"));
    }

    void highlightUnmatchedDelimitersStayLiteral()
    {
        for (const QString &source : {QStringLiteral("unmatched == text\n"),
                                      QStringLiteral("empty ==== text\n")}) {
            const Document doc = parseDocument(source);
            QCOMPARE(Export::plainText(doc), source.trimmed());
            const QString saved = serializeDocument(doc);
            QCOMPARE(Export::plainText(parseDocument(saved)), source.trimmed());
            QCOMPARE(reserialize(saved), saved);
        }
    }
};

QTEST_MAIN(MarkdownTest)
#include "MarkdownTest.moc"
