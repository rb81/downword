#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"
#include "markdown/DocumentRenderer.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextTable>

// Verifies the clipboard behaviors: copy writes Markdown source, cut is
// copy + the normalized delete as one undo step, and paste parses Markdown
// back into structure. Ports the macOS writeSelection / cut / pasteContents
// semantics for the common paths.
class ClipboardTest : public QObject
{
    Q_OBJECT

    static std::unique_ptr<QTextEdit> makeEditor(const QString &source)
    {
        auto editor = std::make_unique<QTextEdit>();
        md::renderToDocument(md::parseDocument(source), editor->document(),
                             md::RenderStyle::system());
        return editor;
    }

    static QString toMarkdown(QTextEdit *editor)
    {
        return md::serializeDocument(md::documentToModel(editor->document()));
    }

    static void selectAll(QTextEdit *editor)
    {
        QTextCursor c = editor->textCursor();
        c.select(QTextCursor::Document);
        editor->setTextCursor(c);
    }

    static void selectRange(QTextEdit *editor, int from, int to)
    {
        QTextCursor c = editor->textCursor();
        c.setPosition(from);
        c.setPosition(to, QTextCursor::KeepAnchor);
        editor->setTextCursor(c);
    }

    static QString clipboardText()
    {
        return QGuiApplication::clipboard()->text();
    }

    static QString clipboardMarkdown()
    {
        const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
        return mime && mime->hasFormat(QStringLiteral("text/markdown"))
            ? QString::fromUtf8(mime->data(QStringLiteral("text/markdown")))
            : QString();
    }

    static void setClipboardMarkdown(const QString &markdown)
    {
        auto *mime = new QMimeData;
        mime->setText(markdown);
        mime->setData(QStringLiteral("text/markdown"), markdown.toUtf8());
        QGuiApplication::clipboard()->setMimeData(mime);
    }

private slots:
    void highlightCopyPaste()
    {
        auto source = makeEditor(QStringLiteral("==marked==\n"));
        selectAll(source.get());
        QVERIFY(Editing::handleCopyKey(source.get()));
        QCOMPARE(clipboardMarkdown(), QStringLiteral("==marked==\n"));
        auto target = makeEditor(QString());
        QVERIFY(Editing::handlePasteKey(target.get()));
        QCOMPARE(toMarkdown(target.get()), QStringLiteral("==marked==\n"));
    }

    void init()
    {
        QGuiApplication::clipboard()->clear();
    }

    void looksLikeMarkdownHeuristic()
    {
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("# Title")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("- item")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("1. item")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("> quote")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("plain **bold** text")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("| a | b |")));
        QVERIFY(md::looksLikeMarkdown(QStringLiteral("see [x](https://e.com)")));
        QVERIFY(!md::looksLikeMarkdown(QStringLiteral("just plain text")));
        QVERIFY(!md::looksLikeMarkdown(QStringLiteral("")));
    }

    void copyWholeDocumentProducesMarkdown()
    {
        const QString source = QStringLiteral("# Title\n\n- a\n- b\n\n> quote\n");
        auto editor = makeEditor(source);
        selectAll(editor.get());
        QVERIFY(Editing::handleCopyKey(editor.get()));
        QCOMPARE(clipboardText(), source);
        QCOMPARE(clipboardMarkdown(), source);
    }

    void copyPartialParagraphIsInlineOnly()
    {
        auto editor = makeEditor(QStringLiteral("# Head\n\nHello brave world\n"));
        // Select "brave" inside the body paragraph (offsets in the RENDERED
        // text — heading markers are stripped there).
        const QString text = editor->document()->toPlainText();
        const int from = text.indexOf(QStringLiteral("brave"));
        selectRange(editor.get(), from, from + 5);
        QVERIFY(Editing::handleCopyKey(editor.get()));
        QCOMPARE(clipboardText(), QStringLiteral("brave"));
    }

    void copyPartialListItemStripsMarker()
    {
        auto editor = makeEditor(QStringLiteral("- alpha beta\n"));
        // Select "beta" — the rendered block starts with the literal marker.
        const QString text = editor->document()->toPlainText();
        const int from = text.indexOf(QStringLiteral("beta"));
        selectRange(editor.get(), from, from + 4);
        QVERIFY(Editing::handleCopyKey(editor.get()));
        QCOMPARE(clipboardText(), QStringLiteral("beta"));
        QVERIFY(!clipboardText().contains(QStringLiteral("alpha")));
    }

    void copyTableCellEscapesLeadingMarkers()
    {
        auto editor = makeEditor(QStringLiteral("| a |\n| --- |\n| # not heading |\n"));
        QTextTable *table = nullptr;
        for (auto it = editor->document()->rootFrame()->begin(); !it.atEnd(); ++it) {
            if (auto *t = qobject_cast<QTextTable *>(it.currentFrame()))
                table = t;
        }
        QVERIFY(table);
        const QTextTableCell cell = table->cellAt(1, 0);
        QTextCursor c = cell.firstCursorPosition();
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        editor->setTextCursor(c);
        QVERIFY(Editing::handleCopyKey(editor.get()));
        QCOMPARE(clipboardMarkdown(), QStringLiteral("\\# not heading"));
        QCOMPARE(clipboardText(), QStringLiteral("# not heading"));
    }

    void cutCopiesAndDeletesAsOneUndoStep()
    {
        auto editor = makeEditor(QStringLiteral("- alpha\n- beta\n"));
        // Select the first item's marker zone: cut behaves like the
        // normalized selection delete (outdent/exit), not a raw delete.
        QTextCursor c = editor->textCursor();
        c.setPosition(0);
        c.setPosition(2, QTextCursor::KeepAnchor); // the "• " prefix
        editor->setTextCursor(c);

        QVERIFY(Editing::handleCutKey(editor.get()));
        QVERIFY(!clipboardText().isEmpty());
        const QString afterCut = toMarkdown(editor.get());
        QVERIFY(afterCut != QStringLiteral("- alpha\n- beta\n"));

        // One undo restores the whole document.
        editor->undo();
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("- alpha\n- beta\n"));
    }

    void cutKeyRoutingWorksThroughKeyPress()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("hello world\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        selectAll(&tab);
        QTest::keyClick(&tab, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(clipboardText(), QStringLiteral("hello world\n"));
        QCOMPARE(toMarkdown(&tab), QString());
    }

    void pasteMarkdownIntoEmptyParagraphRoundTrips()
    {
        auto editor = makeEditor(QString());
        setClipboardMarkdown(QStringLiteral("- a\n- b\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("- a\n- b\n"));
    }

    void pasteHeadingIntoEmptyParagraphAdoptsFormat()
    {
        auto editor = makeEditor(QStringLiteral("body\n"));
        // Cursor in a fresh empty paragraph at the end.
        QTextCursor c = editor->textCursor();
        c.movePosition(QTextCursor::End);
        c.insertBlock();
        editor->setTextCursor(c);

        setClipboardMarkdown(QStringLiteral("# Title\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("body\n\n# Title\n"));
    }

    void pasteSingleInlineMergesMidText()
    {
        auto editor = makeEditor(QStringLiteral("Hello world\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(6); // "Hello |world"
        editor->setTextCursor(c);
        // Inline tokens travel with the merge. (Trailing spaces at the
        // paste edge follow Markdown paragraph parsing and are trimmed —
        // noted in the plan.)
        setClipboardMarkdown(QStringLiteral("**brave**"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("Hello **brave**world\n"));
    }

    void pastePlainTextWithoutMarkdownFallsThrough()
    {
        auto editor = makeEditor(QStringLiteral("x\n"));
        QGuiApplication::clipboard()->setText(QStringLiteral("just plain text"));
        QVERIFY(!Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("x\n"));
    }

    void pasteMultiBlockMidTextInsertsWholeBlocks()
    {
        auto editor = makeEditor(QStringLiteral("Hello world\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(5);
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("# A\n\n# B\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        const QString md = toMarkdown(editor.get());
        QVERIFY(md.contains(QStringLiteral("# A")));
        QVERIFY(md.contains(QStringLiteral("# B")));
        QVERIFY(md.contains(QStringLiteral("Hello")));
        QVERIFY(md.contains(QStringLiteral("world")));
    }

    void copyPasteRoundTripPreservesStructure()
    {
        const QString source = QStringLiteral(
            "# Title\n\n- a\n- b\n\n> quote\n\n```\ncode\n```\n\n| x |\n| --- |\n| y |\n");
        auto editor = makeEditor(source);
        selectAll(editor.get());
        QVERIFY(Editing::handleCopyKey(editor.get()));
        selectAll(editor.get());
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), source);
    }

    void pasteTableRoundTrips()
    {
        auto editor = makeEditor(QString());
        setClipboardMarkdown(QStringLiteral("| x |\n| --- |\n| y |\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("| x |\n| --- |\n| y |\n"));
    }

    void pasteListJoinsTouchingList()
    {
        auto editor = makeEditor(QStringLiteral("- one\n- two\n"));
        QTextCursor c = editor->textCursor();
        c.movePosition(QTextCursor::End);
        c.insertBlock();
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("- three\n- four\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        const QString md = toMarkdown(editor.get());
        // Markdown reads touching lists of one type as one list.
        QCOMPARE(md, QStringLiteral("- one\n- two\n- three\n- four\n"));
    }

    void pasteBelowTableStaysBelowTable()
    {
        const QString table = QStringLiteral("| a | b |\n| --- | --- |\n| c | d |\n");
        auto editor = makeEditor(table + QStringLiteral("\nafter\n"));
        QTextCursor c = editor->textCursor();
        c.movePosition(QTextCursor::End);
        c.movePosition(QTextCursor::StartOfBlock);
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("# one\n\n- two\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.startsWith(table + QStringLiteral("\n# one\n\n- two")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("after")), qPrintable(md));
    }

    void pasteBlocksIntoCellStayInCell()
    {
        auto editor = makeEditor(QStringLiteral("| a | b |\n| --- | --- |\n| c | d |\n"));
        QTextCursor c = editor->document()->find(QStringLiteral("d"));
        c.setPosition(c.selectionEnd());
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("# one\n\n- two\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()),
                 QStringLiteral("| a | b |\n| --- | --- |\n| c | done<br>two |\n"));
    }

    void pasteOverSelectionReplacesIt()
    {
        auto editor = makeEditor(QStringLiteral("Hello world\n"));
        selectRange(editor.get(), 0, 5); // "Hello"
        setClipboardMarkdown(QStringLiteral("Goodbye"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("Goodbye world\n"));
    }

    void undoAfterPasteIsOneStep()
    {
        auto editor = makeEditor(QStringLiteral("start\n"));
        QTextCursor c = editor->textCursor();
        c.movePosition(QTextCursor::End);
        c.insertBlock();
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("# A\n\n- x\n- y\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        const QString pasted = toMarkdown(editor.get());
        QVERIFY(pasted != QStringLiteral("start\n"));
        editor->undo();
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("start\n"));
        editor->redo();
        QCOMPARE(toMarkdown(editor.get()), pasted);
    }

    void copyQuoteRangeKeepsQuoteStructure()
    {
        auto editor = makeEditor(QStringLiteral("> quoted line\n> second\n\nafter\n"));
        // Select both quote lines fully (rendered offsets).
        const QString text = editor->document()->toPlainText();
        const int from = 0;
        const int to = text.indexOf(QStringLiteral("after"));
        selectRange(editor.get(), from, to);
        QVERIFY(Editing::handleCopyKey(editor.get()));
        QCOMPARE(clipboardText(), QStringLiteral("> quoted line\n> second\n"));
    }

    void pasteInsideCodeBlockFallsThrough()
    {
        auto editor = makeEditor(QStringLiteral("```\ncode\n```\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(2); // inside the code block
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("# Not a heading here\n"));
        QVERIFY(!Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("```\ncode\n```\n"));
    }

    void pasteAtListItemStartKeepsItemIntact()
    {
        // Regression: splitting at the item's text start used to leave an
        // empty list-item remnant that serialized as real content.
        auto editor = makeEditor(QStringLiteral("- alpha\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(2); // after the "• " prefix, start of the item text
        editor->setTextCursor(c);
        setClipboardMarkdown(QStringLiteral("X\n\nY\n"));
        QVERIFY(Editing::handlePasteKey(editor.get()));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("X\n\nY\n\n- alpha\n"));
    }
};

QTEST_MAIN(ClipboardTest)
#include "ClipboardTest.moc"
