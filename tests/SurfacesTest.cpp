#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"
#include "markdown/Properties.h"
#include "markdown/Surfaces.h"

#include <QAbstractTextDocumentLayout>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextEdit>

// Verifies the document surfaces (quote bands with accent bars, code block
// surfaces) against the
// objects they enclose, and that they are painted.
class SurfacesTest : public QObject
{
    Q_OBJECT

    static std::unique_ptr<QTextDocument> makeDoc(const QString &source, qreal width = 800)
    {
        auto doc = std::make_unique<QTextDocument>();
        md::RenderStyle style = md::RenderStyle::system();
        md::renderToDocument(md::parseDocument(source), doc.get(), style);
        doc->setTextWidth(width);
        return doc;
    }

    static const md::SurfaceRun *findRun(const QList<md::SurfaceRun> &runs, md::SurfaceRun::Kind kind,
                                         int key = -1)
    {
        for (const md::SurfaceRun &r : runs)
            if (r.kind == kind && (key < 0 || r.key == key))
                return &r;
        return nullptr;
    }

    static QRectF rectOf(QTextDocument *doc, const QString &needle)
    {
        for (const md::DocumentLayout::Node &n : md::DocumentLayout::of(doc)->nodes())
            if (!n.table && n.block.text().contains(needle))
                return n.rect;
        return QRectF();
    }

    static qreal px(qreal points) { return qRound(points * md::RenderStyle::system().ptToPx); }

private slots:
    void highlightRestylesWithoutEditing()
    {
        auto doc = makeDoc(QStringLiteral("==highlight==\n"));
        QTextCursor cursor(doc.get());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(QStringLiteral("!"));
        const QString before = md::serializeDocument(md::documentToModel(doc.get()));
        const int undoSteps = doc->availableUndoSteps();
        md::DocumentLayout *layout = md::DocumentLayout::of(doc.get());
        md::RenderStyle style = layout->style();
        style.highlightBackground = QColor(3, 42, 211);
        layout->setStyle(style);
        doc->size();
        bool found = false;
        for (const QTextLayout::FormatRange &range : doc->begin().layout()->formats())
            found |= range.format.background().color() == style.highlightBackground;
        QVERIFY(found);
        QCOMPARE(md::serializeDocument(md::documentToModel(doc.get())), before);
        QCOMPARE(doc->availableUndoSteps(), undoSteps);
    }

    void quoteBandGeometry()
    {
        auto doc = makeDoc(QStringLiteral("before\n\n> quoted one\n> quoted two\n\nafter\n"));
        const md::RenderStyle style = md::RenderStyle::system();
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 1);
        const md::SurfaceRun &run = runs.first();
        QCOMPARE(run.kind, md::SurfaceRun::Quote);
        QCOMPARE(run.depth, 1);

        // The band spans the text column, padded evenly around the text.
        const qreal margin = doc->documentMargin();
        const QRectF text = rectOf(doc.get(), QStringLiteral("quoted one"));
        QCOMPARE(run.band.left(), margin);
        QCOMPARE(run.band.right(), doc->textWidth() - margin);
        QCOMPARE(run.band.top(), text.top() - px(style.blockquotePadding));
        QCOMPARE(run.band.bottom(), text.bottom() + px(style.blockquotePadding));

        QVERIFY(run.bar.left() == run.band.left() && run.bar.right() < text.left());
        QCOMPARE(run.bar.top(), run.band.top());
        QCOMPARE(run.bar.bottom(), run.band.bottom());
    }

    void nestedQuoteBars()
    {
        auto doc = makeDoc(QStringLiteral("> outer\n> > inner\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 2);
        const md::SurfaceRun &outer = runs[0], &inner = runs[1];
        QCOMPARE(outer.depth, 1);
        QCOMPARE(inner.depth, 2);
        QVERIFY(outer.key != inner.key);
        // The inner quote lines up with the outer quote's text, inside its band.
        QCOMPARE(inner.band.left(), rectOf(doc.get(), QStringLiteral("outer")).left());
        QVERIFY(outer.band.contains(inner.band));
        QCOMPARE(inner.bar.left() - inner.band.left(), outer.bar.left() - outer.band.left());
        QCOMPARE(outer.band.bottom() - inner.band.bottom(),
                 inner.band.bottom() - rectOf(doc.get(), QStringLiteral("inner")).bottom());
    }

    void separateQuotesAreDistinctRuns()
    {
        auto doc = makeDoc(QStringLiteral("> first\n\nmid\n\n> second\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 2);
        QVERIFY(runs[0].key != runs[1].key);
        // The middle paragraph sits between the two bands.
        QVERIFY(runs[0].band.bottom() < runs[1].band.top());
    }

    void listInsideQuoteSharesTheBand()
    {
        auto doc = makeDoc(QStringLiteral("> quoted\n> - item one\n> - item two\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 1);
        QVERIFY(runs.first().band.contains(rectOf(doc.get(), QStringLiteral("item two"))));
    }

    void tableInsideQuoteSharesTheBand()
    {
        auto doc = makeDoc(QStringLiteral(
            "> quoted\n>\n> | a | b |\n> | --- | --- |\n> | 1 | 2 |\n\nafter\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 1);
        for (const md::DocumentLayout::Node &n : md::DocumentLayout::of(doc.get())->nodes())
            if (n.table)
                QVERIFY(runs.first().band.contains(n.rect));
    }

    void codeSurfaceGeometry()
    {
        auto doc = makeDoc(QStringLiteral(
            "before\n\n```swift\nlet x = 1\nlet y = 2\n```\n\nafter\n"));
        const md::RenderStyle style = md::RenderStyle::system();
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 1);
        const md::SurfaceRun &run = runs.first();
        QCOMPARE(run.kind, md::SurfaceRun::Code);
        QCOMPARE(run.label, QStringLiteral("swift"));

        const qreal margin = doc->documentMargin();
        QCOMPARE(run.band.left(), margin);
        QCOMPARE(run.band.right(), doc->textWidth() - margin);
        const qreal padding = px(style.codeBlockPadding);
        const QRectF first = rectOf(doc.get(), QStringLiteral("let x"));
        QCOMPARE(run.band.top(), first.top() - padding);
        QCOMPARE(run.band.left(), first.left() - padding);
        QCOMPARE(run.band.bottom(), rectOf(doc.get(), QStringLiteral("let y")).bottom() + padding);

        // The label sits in the top right corner, above the first line.
        QVERIFY(!run.labelRect.isNull());
        QVERIFY(run.band.contains(run.labelRect));
    }

    void frontmatterLabel()
    {
        auto doc = makeDoc(QStringLiteral("---\ntitle: Test\n---\n\nbody\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        const md::SurfaceRun *code = findRun(runs, md::SurfaceRun::Code);
        QVERIFY(code);
        QCOMPARE(code->label, QStringLiteral("Metadata"));
    }

    void noSurfacesForPlainDoc()
    {
        auto doc = makeDoc(QStringLiteral(
            "para one\n\n# heading\n\n- item\n\n1. numbered\n"));
        QVERIFY(md::computeSurfaces(*doc).isEmpty());
    }

    void dividerRuleGeometry()
    {
        auto doc = makeDoc(QStringLiteral("aaa\n\n---\n\nbbb\n"));
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 1);
        const md::SurfaceRun &run = runs.first();
        QCOMPARE(run.kind, md::SurfaceRun::Divider);
        const qreal margin = doc->documentMargin();
        QCOMPARE(run.band.left(), margin);
        QCOMPARE(run.band.right(), doc->textWidth() - margin);
        QCOMPARE(run.band.top() - rectOf(doc.get(), QStringLiteral("aaa")).bottom(),
                 rectOf(doc.get(), QStringLiteral("bbb")).top() - run.band.bottom());

        // The caret is centred on the rule.
        for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
            if (b.blockFormat().intProperty(md::BlockKind) == int(md::Block::Divider)) {
                const QRectF caret = doc->documentLayout()->blockBoundingRect(b);
                QVERIFY(qAbs(caret.center().y() - run.band.center().y()) <= 1);
            }
        }
    }

    void paintSmokeTest()
    {
        md::RenderStyle style = md::RenderStyle::system();
        style.quoteBackground = QColor(0xff, 0x00, 0x00);
        style.quoteBar = QColor(0x00, 0x00, 0xff);
        style.codeSurface = QColor(0x00, 0x80, 0x00);
        style.codeBorder = QColor(0x00, 0x00, 0x00);

        auto doc = std::make_unique<QTextDocument>();
        md::renderToDocument(md::parseDocument(QStringLiteral(
                                 "before\n\n> quoted text here\n\n```\ncode line\n```\n\nafter\n")),
                             doc.get(), style);
        doc->setTextWidth(800);
        const QList<md::SurfaceRun> runs = md::computeSurfaces(*doc);
        QCOMPARE(runs.size(), 2);

        const int width = 800;
        const int height = int(doc->size().height()) + 2;
        QImage image(width, height, QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        doc->drawContents(&painter, QRectF(0, 0, width, height));
        painter.end();

        const md::SurfaceRun &quote = runs[0];
        const md::SurfaceRun &code = runs[1];
        // Band center away from text and bars shows the band color; the
        // text drawn on top leaves the fill visible between glyphs.
        const QPointF quoteProbe(quote.band.center().x(), quote.band.top() + 2);
        QCOMPARE(image.pixelColor(quoteProbe.toPoint()), QColor(0xff, 0x00, 0x00));
        // Accent bar color at the bar's x, near the band top.
        const QPointF barProbe(quote.bar.center().x(), quote.band.top() + 2);
        QCOMPARE(image.pixelColor(barProbe.toPoint()), QColor(0x00, 0x00, 0xff));
        // Code surface fill visible at its left edge (text is indented).
        const QPointF codeProbe(code.band.left() + 3, code.band.center().y());
        QCOMPARE(image.pixelColor(codeProbe.toPoint()), QColor(0x00, 0x80, 0x00));
        // Outside any surface stays white.
        QCOMPARE(image.pixelColor(QPoint(width - 5, 2)), QColor(0xff, 0xff, 0xff));
    }

    void surfacesFollowEdits()
    {
        // Toggling a quote through the editing layer updates BlockPath, and
        // the surfaces follow the path — no separate state to sync.
        QTextEdit editor;
        md::renderToDocument(md::parseDocument(QStringLiteral("plain paragraph\n")),
                             editor.document(), md::RenderStyle::system());
        editor.document()->setTextWidth(800);
        QVERIFY(md::computeSurfaces(*editor.document()).isEmpty());

        QTextCursor cursor = editor.textCursor();
        cursor.select(QTextCursor::Document);
        editor.setTextCursor(cursor);
        Editing::toggleQuote(&editor);

        QList<md::SurfaceRun> runs = md::computeSurfaces(*editor.document());
        QCOMPARE(runs.size(), 1);
        QCOMPARE(runs.first().kind, md::SurfaceRun::Quote);
        QCOMPARE(runs.first().depth, 1);

        // Round-trip still holds after the edit.
        QCOMPARE(md::serializeDocument(md::documentToModel(editor.document())),
                 QStringLiteral("> plain paragraph\n"));

        cursor.select(QTextCursor::Document);
        editor.setTextCursor(cursor);
        Editing::toggleQuote(&editor);
        QVERIFY(md::computeSurfaces(*editor.document()).isEmpty());
    }
};

QTEST_MAIN(SurfacesTest)
#include "SurfacesTest.moc"
