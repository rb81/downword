#include "DocumentTab.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"

#include <QFile>
#include <QTemporaryDir>
#include <QAbstractTextDocumentLayout>
#include <QTest>
#include <QTextDocument>
#include <QTextTable>

using namespace md;

// Regression tests for table rendering and cursor placement around tables.

class TableTest : public QObject
{
    Q_OBJECT

    static QTextDocument *render(const QString &source)
    {
        auto *doc = new QTextDocument;
        renderToDocument(parseDocument(source), doc, RenderStyle::system());
        return doc;
    }

    // Sequence of root-frame entries: "b:<text>" for blocks, "T" for tables.
    static QStringList structure(QTextDocument *doc)
    {
        QStringList out;
        for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it) {
            if (QTextBlock b = it.currentBlock(); b.isValid())
                out << QStringLiteral("b:") + b.text();
            else if (qobject_cast<QTextTable *>(it.currentFrame()))
                out << QStringLiteral("T");
        }
        return out;
    }

    static QTextTable *onlyTable(QTextDocument *doc)
    {
        for (auto it = doc->rootFrame()->begin(); !it.atEnd(); ++it)
            if (auto *t = qobject_cast<QTextTable *>(it.currentFrame()))
                return t;
        return nullptr;
    }

private slots:
    void noPhantomBlockBeforeTable()
    {
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("Before.\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n")));
        QCOMPARE(structure(doc.get()),
                 (QStringList{QStringLiteral("b:Before."), QStringLiteral("T"), QStringLiteral("b:After.")}));
    }

    void tableAtDocumentStart()
    {
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n")));
        // insertTable splits the initial empty block; the remnant in front of
        // the table owns the frame's beginning marker, so Qt cannot delete it
        // without destroying the table. It round-trips away and typing in it
        // prepends a paragraph, so it stays as the document's editable first
        // line.
        QCOMPARE(structure(doc.get()),
                 (QStringList{QStringLiteral("b:"), QStringLiteral("T"), QStringLiteral("b:After.")}));
    }

    void consecutiveTables()
    {
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("| a |\n| --- |\n| 1 |\n\n| b |\n| --- |\n| 2 |\n")));
        // Same Qt-inherent remnant between the tables: an editable empty line
        // where a paragraph can be inserted between them.
        QCOMPARE(structure(doc.get()),
                 (QStringList{QStringLiteral("b:"), QStringLiteral("T"), QStringLiteral("b:"),
                              QStringLiteral("T"), QStringLiteral("b:")}));
    }

    void tableAsLastBlock()
    {
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("Before.\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n")));
        // The block Qt keeps after a table is the line to carry on typing.
        // The reverse mapping drops it.
        QCOMPARE(structure(doc.get()),
                 (QStringList{QStringLiteral("b:Before."), QStringLiteral("T"), QStringLiteral("b:")}));
    }

    void tableRoundTripsThroughRendering()
    {
        const QString source =
            QStringLiteral("Before.\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n");
        std::unique_ptr<QTextDocument> doc(render(source));
        QCOMPARE(serializeDocument(documentToModel(doc.get())), source);
    }

    void nestedTableRoundTrips()
    {
        const QString source = QStringLiteral(
            "> | q | table |\n> | --- | --- |\n> | 1 | 2 |\n");
        std::unique_ptr<QTextDocument> doc(render(source));
        QCOMPARE(serializeDocument(documentToModel(doc.get())), source);
    }

    void typingInLeadingRemnantPrependsParagraph()
    {
        // The remnant block in front of a document-start table is the
        // document's editable first line: typing there must serialize as a
        // paragraph before the table.
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("| a | b |\n| --- | --- |\n| 1 | 2 |\n")));
        QTextCursor c(doc.get());
        c.setPosition(0);
        c.insertText(QStringLiteral("Hello"));
        QCOMPARE(serializeDocument(documentToModel(doc.get())),
                 QStringLiteral("Hello\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n"));
    }

    void tableSpansFullWidth()
    {
        std::unique_ptr<QTextDocument> doc(render(
            QStringLiteral("| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n")));
        doc->setTextWidth(800);
        QTextTable *table = onlyTable(doc.get());
        QVERIFY(table);
        const QRectF rect = doc->documentLayout()->frameBoundingRect(table);
        QCOMPARE(rect.left(), doc->documentMargin());
        QCOMPARE(rect.right(), 800 - doc->documentMargin());
    }

    // --- cursor placement, exercised on a real widget ---

    void clickRightOfTableLandsInCell()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("t.md");
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Before.\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n");
        }
        DocumentTab tab;
        QString err;
        QVERIFY2(tab.load(path, &err), qPrintable(err));
        tab.resize(640, 480);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));

        QTextTable *table = onlyTable(tab.document());
        QVERIFY(table);
        const QTextCursor inCell = table->cellAt(1, 1).firstCursorPosition();
        const QRect cellRect = tab.cursorRect(inCell);

        // Far to the right of the cell text, at the table's height: the click
        // must land in the table's row, not jump to the block after the table.
        QTest::mouseClick(tab.viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(cellRect.right() + 150, cellRect.center().y()));
        const QTextCursor c = tab.textCursor();
        QVERIFY(qobject_cast<QTextTable *>(c.currentFrame()) == table);
        QCOMPARE(table->cellAt(c).row(), 1);
    }

    void downFromParagraphEntersTableDirectly()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("t.md");
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Before.\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\nAfter.\n");
        }
        DocumentTab tab;
        QString err;
        QVERIFY2(tab.load(path, &err), qPrintable(err));
        tab.resize(640, 480);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));

        QTextCursor c(tab.document());
        c.setPosition(0);
        tab.setTextCursor(c);
        tab.moveCursor(QTextCursor::Down);
        // One Down from the paragraph above must reach the table's first cell;
        // a phantom empty block in between would swallow this keystroke.
        QVERIFY(qobject_cast<QTextTable *>(tab.textCursor().currentFrame()));
    }
};

QTEST_MAIN(TableTest)
#include "TableTest.moc"
