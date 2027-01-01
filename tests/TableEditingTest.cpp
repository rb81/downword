#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Properties.h"
#include "markdown/Serializer.h"

#include <QTest>
#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextFrame>
#include <QTextTable>

// Table editing behaviors, ported from the macOS TableEditingTests,
// TableNavigationTests and TableIntegrityTests (EditorController.swift
// MARK: Table Manipulation, TableStructure.swift). Commands are verified
// against the macOS test expectations and round-trip stability
// (parse(serialize(doc)) == serialize(doc)); caret movement is driven
// through DocumentTab key events on a laid-out offscreen widget.
class TableEditingTest : public QObject
{
    Q_OBJECT

    // Render source into an editor, returning the editor.
    static std::unique_ptr<QTextEdit> makeEditor(const QString &source)
    {
        auto editor = std::make_unique<QTextEdit>();
        md::renderToDocument(md::parseDocument(source), editor->document(),
                             md::RenderStyle::system());
        return editor;
    }

    // A laid-out DocumentTab for key-driven and geometry-dependent tests.
    static std::unique_ptr<DocumentTab> makeTab(const QString &source, int width = 360)
    {
        auto tab = std::make_unique<DocumentTab>();
        md::renderToDocument(md::parseDocument(source), tab->document(),
                             md::RenderStyle::system());
        tab->resize(width, 640);
        tab->show();
        QApplication::processEvents();
        return tab;
    }

    static QString markdownOf(QTextEdit *e)
    {
        return md::serializeDocument(md::documentToModel(e->document()));
    }

    // Round-trip stability: serializing the parsed serialization is identity.
    static bool roundTripStable(QTextEdit *e)
    {
        const QString m = markdownOf(e);
        return md::serializeDocument(md::parseDocument(m)) == m;
    }

    // Places the caret at the start of the first cell whose text contains
    // needle. Works on both QTextEdit and DocumentTab.
    static bool cursorInCell(QTextEdit *e, const QString &needle)
    {
        for (QTextFrame *f : e->document()->rootFrame()->childFrames()) {
            QTextTable *t = qobject_cast<QTextTable *>(f);
            if (!t)
                continue;
            for (int r = 0; r < t->rows(); ++r)
                for (int c = 0; c < t->columns(); ++c) {
                    QTextCursor cur = t->cellAt(r, c).firstCursorPosition();
                    if (cur.block().text().contains(needle)) {
                        e->setTextCursor(cur);
                        QApplication::processEvents();
                        return true;
                    }
                }
        }
        return false;
    }

    static QTextTable *caretTable(QTextEdit *e)
    {
        return qobject_cast<QTextTable *>(e->textCursor().currentFrame());
    }

    static int caretCellRow(QTextEdit *e)
    {
        int row = -1, col = -1;
        Editing::tableAtCursor(e, &row, &col);
        return row;
    }

    static int caretCellCol(QTextEdit *e)
    {
        int row = -1, col = -1;
        Editing::tableAtCursor(e, &row, &col);
        return col;
    }

    static QString caretCellText(QTextEdit *e)
    {
        int row = -1, col = -1;
        QTextTable *t = Editing::tableAtCursor(e, &row, &col);
        if (!t)
            return QStringLiteral("<outside>");
        return t->cellAt(row, col).firstCursorPosition().block().text();
    }

    static void pressKey(QTextEdit *e, Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        // Letter keys carry their character as text, like real key events.
        QString text;
        if (key >= Qt::Key_A && key <= Qt::Key_Z && mods == Qt::NoModifier)
            text = QString(QChar('a' + (key - Qt::Key_A)));
        QKeyEvent event(QEvent::KeyPress, key, mods, text);
        QApplication::sendEvent(e, &event);
        QApplication::processEvents();
    }

    // Every fragment of a cell bold (row 0) or plain (body rows without a
    // strong token) — the fresh-render header rule.
    static bool cellFragmentsBold(QTextTable *t, int row, int col, bool bold)
    {
        const QTextTableCell cell = t->cellAt(row, col);
        const int cellEnd = cell.lastCursorPosition().position();
        for (QTextBlock b = cell.firstCursorPosition().block();
             b.isValid() && b.position() <= cellEnd; b = b.next())
            for (auto it = b.begin(); !it.atEnd(); ++it) {
                const QTextFragment f = it.fragment();
                if (!f.isValid() || f.text().isEmpty())
                    continue;
                if (md::isBold(f.charFormat()) != bold)
                    return false;
            }
        return true;
    }

private slots:
    void highlightInCellAndHardBreak()
    {
        auto tab = makeTab(QStringLiteral("| A | B |\n| --- | --- |\n| one | two |\n"));
        QVERIFY(cursorInCell(tab.get(), QStringLiteral("one")));
        QTextCursor cursor = tab->textCursor();
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        tab->setTextCursor(cursor);
        Editing::applyCommand(tab.get(), QStringLiteral("highlight"));
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| ==one== | two |\n"));
        cursor = tab->textCursor();
        cursor.clearSelection();
        tab->setTextCursor(cursor);
        pressKey(tab.get(), Qt::Key_Return, Qt::ShiftModifier);
        pressKey(tab.get(), Qt::Key_X);
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| ==one==<br>x | two |\n"));
        QVERIFY(roundTripStable(tab.get()));
    }

    void highlightCellRectangle()
    {
        auto editor = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| one | two |\n"));
        QVERIFY(cursorInCell(editor.get(), QStringLiteral("one")));
        QTextTable *table = caretTable(editor.get());
        QVERIFY(table);
        Editing::TableCellRect rect;
        rect.table = table;
        rect.anchorRow = rect.headRow = 1;
        rect.anchorCol = 0;
        rect.headCol = 1;
        Editing::applyCommand(editor.get(), QStringLiteral("highlight"), &rect);
        QCOMPARE(markdownOf(editor.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| ==one== | ==two== |\n"));
        editor->undo();
        QCOMPARE(markdownOf(editor.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| one | two |\n"));
    }

    void leavingListThatEndsWithTable()
    {
        const QString list = QStringLiteral("- one\n\n  | a | b |\n  | --- | --- |\n  | c | d |\n");
        auto editor = makeEditor(list + QStringLiteral("\n# after\n"));
        editor->setTextCursor(QTextCursor(editor->document()->begin()));
        QVERIFY(Editing::exitContainer(editor.get()));
        editor->insertPlainText(QStringLiteral("typed"));
        const QString md = markdownOf(editor.get());
        QVERIFY2(md.contains(QStringLiteral("| c | d |\n\ntyped\n\n# after")), qPrintable(md));
    }

    // macOS testTabMovesForwardWrapsRowsAndAddsRowAtEnd,
    // testShiftTabMovesBackwardWrapsRowsAndNoOpsOnFirstCell.
    void tabNavigation()
    {
        auto e = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        QVERIFY(Editing::handleTableTabKey(e.get(), false));
        QCOMPARE(caretCellText(e.get()), QStringLiteral("2"));
        QVERIFY(Editing::handleTableTabKey(e.get(), false));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |\n|  |  |\n"));
        QCOMPARE(caretCellRow(e.get()), 2);
        QCOMPARE(caretCellCol(e.get()), 0);
        QVERIFY(roundTripStable(e.get()));

        QVERIFY(Editing::handleTableTabKey(e.get(), true));
        QCOMPARE(caretCellRow(e.get()), 1);
        QCOMPARE(caretCellCol(e.get()), 1);
        QVERIFY(Editing::handleTableTabKey(e.get(), true));
        QCOMPARE(caretCellRow(e.get()), 1);
        QCOMPARE(caretCellCol(e.get()), 0);
        QVERIFY(Editing::handleTableTabKey(e.get(), true));
        QCOMPARE(caretCellRow(e.get()), 0);
        QCOMPARE(caretCellCol(e.get()), 1);
        QVERIFY(Editing::handleTableTabKey(e.get(), true));
        QCOMPARE(caretCellRow(e.get()), 0);
        QCOMPARE(caretCellCol(e.get()), 0);
        const QString before = markdownOf(e.get());
        // Consumed no-op on the very first cell.
        QVERIFY(Editing::handleTableTabKey(e.get(), true));
        QCOMPARE(markdownOf(e.get()), before);
        QCOMPARE(caretCellRow(e.get()), 0);
        QCOMPARE(caretCellCol(e.get()), 0);

        auto plain = makeEditor(QStringLiteral("plain paragraph"));
        QTextCursor c = plain->textCursor();
        c.setPosition(3);
        plain->setTextCursor(c);
        QVERIFY(!Editing::handleTableTabKey(plain.get(), false));
        QVERIFY(!Editing::handleTableTabKey(plain.get(), true));
    }

    // macOS testAlignmentSurvivesAddingARow plus caret placement and the
    // header-bold-by-position rule (testMovingRowsAcrossHeaderKeepsHeaderBold).
    void rowInsertion()
    {
        auto e = makeEditor(
            QStringLiteral("| Left | Center | Right |\n| :--- | :---: | ---: |\n| a | b | c |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("c")));
        QVERIFY(Editing::handleTableTabKey(e.get(), false)); // last cell appends
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Left | Center | Right |\n| :--- | :---: | ---: |\n"
                                "| a | b | c |\n|  |  |  |\n"));

        auto e2 = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("1")));
        QVERIFY(Editing::addTableRowAbove(e2.get()));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n|  |  |\n| 1 | 2 |\n"));
        QCOMPARE(caretCellRow(e2.get()), 1);
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("1")));
        QVERIFY(Editing::addTableRowBelow(e2.get()));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n|  |  |\n| 1 | 2 |\n|  |  |\n"));
        QCOMPARE(caretCellRow(e2.get()), 3);
        QVERIFY(roundTripStable(e2.get()));

        // Adding a row above the header: the new row 0 becomes the bold
        // header and the old header row is demoted to plain body.
        auto e3 = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e3.get(), QStringLiteral("A")));
        QVERIFY(Editing::addTableRowAbove(e3.get()));
        QTextTable *t = caretTable(e3.get());
        QVERIFY(t);
        QCOMPARE(markdownOf(e3.get()),
                 QStringLiteral("|  |  |\n| --- | --- |\n| A | B |\n| 1 | 2 |\n"));
        QVERIFY(cellFragmentsBold(t, 0, 0, true));
        QVERIFY(cellFragmentsBold(t, 1, 0, false));
        QVERIFY(cellFragmentsBold(t, 1, 1, false));
    }

    // macOS testAlignmentSurvivesAddingAndRemovingAColumn,
    // testAddedHeaderColumnIsBold.
    void columnInsertionRemoval()
    {
        auto e = makeEditor(
            QStringLiteral("| Left | Center | Right |\n| :--- | :---: | ---: |\n| a | b | c |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("b")));
        QVERIFY(Editing::addTableColumnRight(e.get()));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Left | Center |  | Right |\n"
                                "| :--- | :---: | --- | ---: |\n"
                                "| a | b |  | c |\n"));
        QCOMPARE(caretCellCol(e.get()), 2);
        QTextTable *t = caretTable(e.get());
        QVERIFY(t);
        QVERIFY(cellFragmentsBold(t, 0, 2, true)); // new header cell is bold
        QVERIFY(Editing::deleteTableColumn(e.get()));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Left | Center | Right |\n| :--- | :---: | ---: |\n"
                                "| a | b | c |\n"));
        QVERIFY(roundTripStable(e.get()));

        auto e2 = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("A")));
        QVERIFY(Editing::addTableColumnLeft(e2.get()));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("|  | A | B |\n| --- | --- | --- |\n|  | 1 | 2 |\n"));
        QCOMPARE(caretCellCol(e2.get()), 0);
    }

    // macOS deleteTableRow guards cells.count > 1: deletion may go down to
    // the header row; the last row and last column are refused.
    void deletionGuards()
    {
        auto e = makeEditor(QStringLiteral("| A |\n| --- |\n| 1 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        QVERIFY(Editing::deleteTableRow(e.get()));
        QCOMPARE(markdownOf(e.get()), QStringLiteral("| A |\n| --- |\n"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("A")));
        QVERIFY(!Editing::deleteTableRow(e.get()));
        QCOMPARE(markdownOf(e.get()), QStringLiteral("| A |\n| --- |\n"));
        QVERIFY(!Editing::deleteTableColumn(e.get()));
    }

    // macOS testMoveRowReordersCellsAndKeepsAlignment,
    // testMoveColumnReordersCellsAndAlignment,
    // testMovingRowsAcrossHeaderKeepsHeaderBoldAndDataPlain.
    void moveRowsAndColumns()
    {
        auto e = makeEditor(
            QStringLiteral("| Left | Right |\n| :--- | ---: |\n| a1 | b1 |\n| a2 | b2 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("a2")));
        QVERIFY(Editing::moveTableRowUp(e.get()));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Left | Right |\n| :--- | ---: |\n| a2 | b2 |\n| a1 | b1 |\n"));
        QCOMPARE(caretCellRow(e.get()), 1);
        QCOMPARE(caretCellText(e.get()), QStringLiteral("a2"));
        QVERIFY(roundTripStable(e.get()));
        // Edge: row 0 refuses with a beep.
        QVERIFY(cursorInCell(e.get(), QStringLiteral("a2")));
        QVERIFY(Editing::moveTableRowUp(e.get()));
        QVERIFY(!Editing::moveTableRowUp(e.get()));

        auto e2 = makeEditor(QStringLiteral("| Left | Right |\n| :--- | ---: |\n| a | b |"));
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("b")));
        QVERIFY(Editing::moveTableColumnLeft(e2.get()));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("| Right | Left |\n| ---: | :--- |\n| b | a |\n"));
        QCOMPARE(caretCellCol(e2.get()), 0);
        QCOMPARE(caretCellText(e2.get()), QStringLiteral("b"));
        QVERIFY(!Editing::moveTableColumnLeft(e2.get())); // edge beep

        // A data row moved up across the header: bold stays by position.
        auto e3 = makeEditor(QStringLiteral("| H | K |\n| --- | --- |\n| a | b |"));
        QVERIFY(cursorInCell(e3.get(), QStringLiteral("a")));
        QVERIFY(Editing::moveTableRowUp(e3.get()));
        QCOMPARE(markdownOf(e3.get()),
                 QStringLiteral("| a | b |\n| --- | --- |\n| H | K |\n"));
        QTextTable *t = caretTable(e3.get());
        QVERIFY(t);
        QVERIFY(cellFragmentsBold(t, 0, 0, true));
        QVERIFY(cellFragmentsBold(t, 0, 1, true));
        QVERIFY(cellFragmentsBold(t, 1, 0, false));
        QVERIFY(cellFragmentsBold(t, 1, 1, false));
    }

    // macOS testSortColumnMovesWholeRowsNaturallyAndKeepsHeader,
    // testSortColumnIsOneUndoStepAndAlreadySortedRecordsNothing.
    void sortColumn()
    {
        auto e = makeEditor(QStringLiteral(
            "| Name | Qty |\n| :--- | ---: |\n| b | 10 |\n| a |  |\n| c | 2 |\n| d | 9 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("Qty")));
        QVERIFY(Editing::sortTableByCurrentColumn(e.get(), true));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Name | Qty |\n| :--- | ---: |\n"
                                "| c | 2 |\n| d | 9 |\n| b | 10 |\n| a |  |\n"));
        QVERIFY(Editing::sortTableByCurrentColumn(e.get(), false));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Name | Qty |\n| :--- | ---: |\n"
                                "| b | 10 |\n| d | 9 |\n| c | 2 |\n| a |  |\n"));
        QVERIFY(roundTripStable(e.get()));

        // Already sorted: no mutation, no undo step recorded.
        e->document()->clearUndoRedoStacks();
        QVERIFY(!Editing::sortTableByCurrentColumn(e.get(), false));
        QVERIFY(!e->document()->isUndoAvailable());

        // Fewer than three rows refuses with a beep.
        auto e2 = makeEditor(QStringLiteral("| A |\n| --- |\n| 1 |"));
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("1")));
        QVERIFY(!Editing::sortTableByCurrentColumn(e2.get(), true));
    }

    void deleteTableCmd()
    {
        // Mid-document: the neighbours keep their breaks and formats.
        auto e = makeEditor(QStringLiteral("Above\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n\nBelow"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        QVERIFY(Editing::deleteTable(e.get()));
        QCOMPARE(markdownOf(e.get()), QStringLiteral("Above\n\nBelow\n"));
        QVERIFY(!caretTable(e.get()));
        QVERIFY(roundTripStable(e.get()));

        // Document start.
        auto e2 = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e2.get(), QStringLiteral("1")));
        QVERIFY(Editing::deleteTable(e2.get()));
        QVERIFY(markdownOf(e2.get()).trimmed().isEmpty());

        // Document end.
        auto e3 = makeEditor(QStringLiteral("Above\n\n| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e3.get(), QStringLiteral("1")));
        QVERIFY(Editing::deleteTable(e3.get()));
        QCOMPARE(markdownOf(e3.get()), QStringLiteral("Above\n"));

        // Differently-formatted neighbours keep their own styles.
        auto e4 = makeEditor(QStringLiteral("# Title\n\n| A |\n| --- |\n| 1 |\n\n> quote"));
        QVERIFY(cursorInCell(e4.get(), QStringLiteral("1")));
        QVERIFY(Editing::deleteTable(e4.get()));
        QCOMPARE(markdownOf(e4.get()), QStringLiteral("# Title\n\n> quote\n"));
    }

    // macOS testReturnInsideTableCellsLeavesTableUnchanged,
    // testEnterAtStartOfFirstCellInsertsBodyLineAboveTable. Enter never
    // splits a cell: a split cell block is invisible to the serializer.
    void enterInCells()
    {
        auto e = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        const QString before = markdownOf(e.get());
        QTextTable *t = caretTable(e.get());
        QVERIFY(t);
        QVERIFY(Editing::handleTableEnterKey(e.get()));
        QCOMPARE(markdownOf(e.get()), before);
        const QTextTableCell cell = t->cellAt(1, 0);
        int blocks = 0;
        for (QTextBlock b = cell.firstCursorPosition().block(); b.isValid()
                 && b.position() <= cell.lastCursorPosition().position(); b = b.next())
            ++blocks;
        QCOMPARE(blocks, 1);

        // Down the column, then out below the table.
        auto walk = makeTab(QStringLiteral("> | A | B |\n> | --- | --- |\n> | 1 | 2 |\n\nAfter"));
        QVERIFY(cursorInCell(walk.get(), QStringLiteral("B")));
        walk->moveCursor(QTextCursor::EndOfBlock);
        pressKey(walk.get(), Qt::Key_Return);
        QCOMPARE(caretCellText(walk.get()), QStringLiteral("2"));
        pressKey(walk.get(), Qt::Key_Return);
        QVERIFY(!Editing::tableAtCursor(walk.get()));
        walk->insertPlainText(QStringLiteral("below"));
        QCOMPARE(markdownOf(walk.get()),
                 QStringLiteral("> | A | B |\n> | --- | --- |\n> | 1 | 2 |\n>\n> below\n\nAfter\n"));

        auto e2 = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |\n\nAfter"));
        QTextTable *t2 = nullptr;
        for (QTextFrame *f : e2->document()->rootFrame()->childFrames())
            if ((t2 = qobject_cast<QTextTable *>(f)))
                break;
        QVERIFY(t2);
        e2->setTextCursor(t2->cellAt(0, 0).firstCursorPosition());
        QVERIFY(Editing::handleTableEnterKey(e2.get()));
        QVERIFY(!Editing::tableAtCursor(e2.get()));
        e2->textCursor().insertText(QStringLiteral("Before"));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("Before\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n\nAfter\n"));

        auto plain = makeEditor(QStringLiteral("plain"));
        QVERIFY(!Editing::handleTableEnterKey(plain.get()));
    }

    // macOS TableNavigationTests: structural vertical movement between
    // cells, driven through DocumentTab key events on a laid-out widget.
    void verticalNavigation()
    {
        const QString ragged = QStringLiteral(
            "| A | B |\n| --- | --- |\n"
            "| one two three four five six seven eight nine ten eleven twelve | short |\n"
            "| last | end |");

        // Down stays in the same column when row heights differ.
        {
            auto tab = makeTab(ragged);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("short")));
            pressKey(tab.get(), Qt::Key_Down);
            QCOMPARE(caretCellText(tab.get()), QStringLiteral("end"));
            QCOMPARE(caretCellCol(tab.get()), 1);
        }
        // Up from the second row lands in the header's column.
        {
            auto tab = makeTab(ragged);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("short")));
            pressKey(tab.get(), Qt::Key_Up);
            QCOMPARE(caretCellText(tab.get()), QStringLiteral("B"));
            QCOMPARE(caretCellRow(tab.get()), 0);
        }
        // Wrapped cells step line by line before leaving the cell.
        {
            auto tab = makeTab(ragged);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("one two")));
            QTextTable *t = caretTable(tab.get());
            QVERIFY(t);
            const QTextBlock tallBlock = t->cellAt(1, 0).firstCursorPosition().block();
            const int lineCount = tallBlock.layout()->lineCount();
            QVERIFY(lineCount > 1);
            for (int step = 1; step < lineCount; ++step) {
                pressKey(tab.get(), Qt::Key_Down);
                QCOMPARE(caretCellText(tab.get()), tallBlock.text());
            }
            pressKey(tab.get(), Qt::Key_Down);
            QCOMPARE(caretCellText(tab.get()), QStringLiteral("last"));
        }
        // The horizontal anchor survives repeated moves through a narrow
        // cell (wide enough that the header cell is a single line).
        {
            auto tab = makeTab(QStringLiteral(
                "| Heading column one | B |\n| --- | --- |\n"
                "| x | y |\n| Another long first column | B |"), 700);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("Heading column one")));
            QTextCursor cur = tab->textCursor();
            cur.setPosition(cur.position() + 17);
            tab->setTextCursor(cur);
            QApplication::processEvents();
            const qreal anchorX = tab->cursorRect().x();
            pressKey(tab.get(), Qt::Key_Down);
            pressKey(tab.get(), Qt::Key_Down);
            QCOMPARE(caretCellText(tab.get()), QStringLiteral("Another long first column"));
            QVERIFY(qAbs(tab->cursorRect().x() - anchorX) < 8.0);
        }
        // The table's edges leave the table; outside tables the default
        // movement runs.
        {
            auto tab = makeTab(QStringLiteral("Above\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n\nBelow"));
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("A")));
            pressKey(tab.get(), Qt::Key_Up);
            QVERIFY(!Editing::tableAtCursor(tab.get()));
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("1")));
            pressKey(tab.get(), Qt::Key_Down);
            QVERIFY(!Editing::tableAtCursor(tab.get()));
        }
        {
            auto tab = makeTab(QStringLiteral("First line\n\nSecond line"));
            QTextCursor c = tab->textCursor();
            c.setPosition(0);
            tab->setTextCursor(c);
            pressKey(tab.get(), Qt::Key_Down);
            QVERIFY(tab->textCursor().position() != 0);
        }
    }

    // Key routing through DocumentTab: Tab/Shift-Tab navigate cells, Enter
    // moves down the column and opens a line above at the first cell's start.
    void keyRouting()
    {
        auto tab = makeTab(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QVERIFY(cursorInCell(tab.get(), QStringLiteral("1")));
        pressKey(tab.get(), Qt::Key_Tab);
        QCOMPARE(caretCellText(tab.get()), QStringLiteral("2"));
        pressKey(tab.get(), Qt::Key_Tab);
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |\n|  |  |\n"));
        pressKey(tab.get(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(caretCellRow(tab.get()), 1);
        QCOMPARE(caretCellCol(tab.get()), 1);

        const QString before = markdownOf(tab.get());
        pressKey(tab.get(), Qt::Key_Return);
        QCOMPARE(markdownOf(tab.get()), before);

        auto tab2 = makeTab(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |"));
        QTextTable *t = nullptr;
        for (QTextFrame *f : tab2->document()->rootFrame()->childFrames())
            if ((t = qobject_cast<QTextTable *>(f)))
                break;
        QVERIFY(t);
        tab2->setTextCursor(t->cellAt(0, 0).firstCursorPosition());
        QApplication::processEvents();
        pressKey(tab2.get(), Qt::Key_Return);
        QVERIFY(!Editing::tableAtCursor(tab2.get()));
        tab2->textCursor().insertText(QStringLiteral("Before"));
        QCOMPARE(markdownOf(tab2.get()),
                 QStringLiteral("Before\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n"));
    }

    // Tables nested in a quote: new cells keep the container path so the
    // round trip and the surface painting stay correct.
    void nestedTables()
    {
        auto e = makeEditor(QStringLiteral("> | A | B |\n> | --- | --- |\n> | 1 | 2 |"));
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        QVERIFY(Editing::addTableRowBelow(e.get()));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("> | A | B |\n> | --- | --- |\n> | 1 | 2 |\n> |  |  |\n"));
        QTextTable *t = caretTable(e.get());
        QVERIFY(t);
        QCOMPARE(t->cellAt(2, 0).firstCursorPosition().block().blockFormat()
                     .property(md::BlockPath).toStringList(),
                 t->cellAt(0, 0).firstCursorPosition().block().blockFormat()
                     .property(md::BlockPath).toStringList());
        QVERIFY(cursorInCell(e.get(), QStringLiteral("1")));
        QVERIFY(Editing::addTableColumnRight(e.get()));
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("> | A |  | B |\n> | --- | --- | --- |\n"
                                "> | 1 |  | 2 |\n> |  |  |  |\n"));
        QVERIFY(roundTripStable(e.get()));
    }

    // Every command declines outside a table.
    void declinedOutsideTables()
    {
        auto e = makeEditor(QStringLiteral("plain paragraph"));
        QVERIFY(!Editing::addTableRowAbove(e.get()));
        QVERIFY(!Editing::addTableRowBelow(e.get()));
        QVERIFY(!Editing::addTableColumnLeft(e.get()));
        QVERIFY(!Editing::addTableColumnRight(e.get()));
        QVERIFY(!Editing::deleteTableRow(e.get()));
        QVERIFY(!Editing::deleteTableColumn(e.get()));
        QVERIFY(!Editing::moveTableRowUp(e.get()));
        QVERIFY(!Editing::moveTableRowDown(e.get()));
        QVERIFY(!Editing::moveTableColumnLeft(e.get()));
        QVERIFY(!Editing::moveTableColumnRight(e.get()));
        QVERIFY(!Editing::sortTableByCurrentColumn(e.get(), true));
        QVERIFY(!Editing::deleteTable(e.get()));
        QVERIFY(!Editing::handleTableEnterKey(e.get()));
        QVERIFY(!Editing::tableAtCursor(e.get()));
    }

    // macOS testHTMLLineBreaksStayInsideTableCellsAcrossRepeatedRoundTrips,
    // testTableLineBreaksDoNotChangeParagraphHardBreakSerialization,
    // testShiftEnterInsideTableCellCreatesMarkdownHardBreakAndSupportsUndo.
    void hardBreaks()
    {
        // Every <br> form parses to a hard break and canonicalizes to <br>.
        for (const QString &tag : {QStringLiteral("<br>"), QStringLiteral("<br/>"),
                                   QStringLiteral("<br />"), QStringLiteral("<BR>")}) {
            auto e = makeEditor(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | x%1y |").arg(tag));
            QTextTable *t = nullptr;
            for (QTextFrame *f : e->document()->rootFrame()->childFrames())
                if ((t = qobject_cast<QTextTable *>(f)))
                    break;
            QVERIFY(t);
            const QTextTableCell cell = t->cellAt(1, 1);
            QVERIFY(cell.firstCursorPosition().block().text().contains(QChar::LineSeparator));
            int blocks = 0;
            for (QTextBlock b = cell.firstCursorPosition().block(); b.isValid()
                     && b.position() <= cell.lastCursorPosition().position(); b = b.next())
                ++blocks;
            QCOMPARE(blocks, 1);
            const QString canonical = QStringLiteral("| A | B |\n| --- | --- |\n| 1 | x<br>y |\n");
            QCOMPARE(markdownOf(e.get()), canonical);
            QString m = canonical;
            for (int i = 0; i < 3; ++i) {
                auto e2 = makeEditor(m);
                m = markdownOf(e2.get());
                QCOMPARE(m, canonical);
            }
        }

        // Paragraph <br> canonicalizes to the two-space form; code spans
        // keep <br> literal.
        auto e2 = makeEditor(QStringLiteral("First<br>second\n\n| Header |\n| --- |\n| One<br>two |"));
        QCOMPARE(markdownOf(e2.get()),
                 QStringLiteral("First  \nsecond\n\n| Header |\n| --- |\n| One<br>two |\n"));
        auto e3 = makeEditor(QStringLiteral("| A |\n| --- |\n| `literal <br>` |"));
        QCOMPARE(markdownOf(e3.get()), QStringLiteral("| A |\n| --- |\n| `literal <br>` |\n"));

        // Shift+Enter in a cell inserts the break as one undo step.
        auto tab = makeTab(QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 12 |"));
        QVERIFY(cursorInCell(tab.get(), QStringLiteral("12")));
        QTextCursor cur = tab->textCursor();
        cur.setPosition(cur.position() + 1);
        tab->setTextCursor(cur);
        const int caret = cur.position();
        pressKey(tab.get(), Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 1<br>2 |\n"));
        QCOMPARE(tab->textCursor().position(), caret + 1);
        QTextTable *t = nullptr;
        for (QTextFrame *f : tab->document()->rootFrame()->childFrames())
            if ((t = qobject_cast<QTextTable *>(f)))
                break;
        QVERIFY(t);
        const QTextTableCell cell = t->cellAt(1, 1);
        int blocks = 0;
        for (QTextBlock b = cell.firstCursorPosition().block(); b.isValid()
                 && b.position() <= cell.lastCursorPosition().position(); b = b.next())
            ++blocks;
        QCOMPARE(blocks, 1);
        QCOMPARE(cell.firstCursorPosition().block().layout()->lineCount(), 2);

        // Typing after the break keeps the ambient format (no token leak).
        tab->textCursor().insertText(QStringLiteral("x"));
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 1<br>x2 |\n"));
        tab->undo();
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 1<br>2 |\n"));
        tab->undo();
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 12 |\n"));
        tab->redo();
        tab->redo();
        QCOMPARE(markdownOf(tab.get()),
                 QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 1<br>x2 |\n"));

        // Outside a table the table handler declines.
        auto plain = makeEditor(QStringLiteral("plain"));
        QVERIFY(!Editing::handleTableHardBreakKey(plain.get()));
    }

    // macOS testBoldToggleDoesNothingInHeaderCells: bold is refused with a
    // beep anywhere in a header row (header bold is by position, never
    // authored); other tokens and body cells are unaffected.
    void headerBoldRefusal()
    {
        auto e = makeEditor(QStringLiteral("| Alpha | B |\n| --- | --- |\n| 1 | 2 |"));
        QTextTable *t = nullptr;
        for (QTextFrame *f : e->document()->rootFrame()->childFrames())
            if ((t = qobject_cast<QTextTable *>(f)))
                break;
        QVERIFY(t);
        const QString before = markdownOf(e.get());

        QTextCursor cur = t->cellAt(0, 0).firstCursorPosition();
        cur.setPosition(cur.position() + 5, QTextCursor::KeepAnchor);
        e->setTextCursor(cur);
        Editing::toggleInline(e.get(), Editing::Token::strong);
        QCOMPARE(markdownOf(e.get()), before);
        QVERIFY(cellFragmentsBold(t, 0, 0, true));

        // Caret without a selection is refused too.
        e->setTextCursor(t->cellAt(0, 0).firstCursorPosition());
        Editing::toggleInline(e.get(), Editing::Token::strong);
        QCOMPARE(markdownOf(e.get()), before);

        // Body cells toggle normally.
        QTextCursor body = t->cellAt(1, 0).firstCursorPosition();
        body.setPosition(body.position() + 1, QTextCursor::KeepAnchor);
        e->setTextCursor(body);
        Editing::toggleInline(e.get(), Editing::Token::strong);
        QCOMPARE(markdownOf(e.get()),
                 QStringLiteral("| Alpha | B |\n| --- | --- |\n| **1** | 2 |\n"));

        // Italic is not refused in the header (macOS guards bold only).
        QTextCursor ital = t->cellAt(0, 0).firstCursorPosition();
        ital.setPosition(ital.position() + 5, QTextCursor::KeepAnchor);
        e->setTextCursor(ital);
        Editing::toggleInline(e.get(), Editing::Token::emphasis);
        QVERIFY(markdownOf(e.get()).contains(QStringLiteral("*Alpha*")));
    }

    // Rectangular cell selection, keyboard side (macOS
    // TableCellSelectionTests: testShiftDownStartsAndGrowsACellRect,
    // testShiftRightWidensAnExistingCellRect,
    // testShiftRightWithoutACellRectStillSelectsText,
    // testShiftDownStopsAtTheLastRow, testAnyOtherSelectionChangeClearsTheCellRect).
    void cellRectKeyboard()
    {
        const QString grid = QStringLiteral(
            "| A | B | C |\n| --- | --- | --- |\n| a1 | b1 | c1 |\n| a2 | b2 | c2 |");
        auto rectStr = [](const Editing::TableCellRect &r) {
            if (!r.placed())
                return QStringLiteral("none");
            return QStringLiteral("(%1,%2)-(%3,%4)")
                .arg(r.anchorRow).arg(r.anchorCol).arg(r.headRow).arg(r.headCol);
        };

        // Shift+Down starts a rect from a cell's edge line and grows it;
        // it stops, consumed, at the last row.
        {
            auto tab = makeTab(grid);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("B")));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            QCOMPARE(rectStr(tab->cellRect()), QStringLiteral("(0,1)-(1,1)"));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            QCOMPARE(rectStr(tab->cellRect()), QStringLiteral("(0,1)-(2,1)"));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            QCOMPARE(rectStr(tab->cellRect()), QStringLiteral("(0,1)-(2,1)"));
        }
        // Shift+Right widens an existing rect; without one it selects text.
        {
            auto tab = makeTab(grid);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("a1")));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            pressKey(tab.get(), Qt::Key_Right, Qt::ShiftModifier);
            QCOMPARE(rectStr(tab->cellRect()), QStringLiteral("(1,0)-(2,1)"));

            auto tab2 = makeTab(grid);
            QVERIFY(cursorInCell(tab2.get(), QStringLiteral("a1")));
            pressKey(tab2.get(), Qt::Key_Right, Qt::ShiftModifier);
            QVERIFY(!tab2->cellRect().placed());
            QVERIFY(tab2->textCursor().hasSelection());
        }
        // Shift+Down from a mid-cell line keeps text selection (the rect
        // starts only from a cell's edge line).
        {
            auto tab = makeTab(QStringLiteral(
                "| A | B |\n| --- | --- |\n"
                "| one two three four five six seven eight nine ten eleven twelve | x |\n"
                "| last | y |"));
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("one two")));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            QVERIFY(!tab->cellRect().placed());
            QVERIFY(tab->textCursor().hasSelection());
        }
        // Any other caret movement clears the rect.
        {
            auto tab = makeTab(grid);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("a1")));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            QVERIFY(tab->cellRect().placed());
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("c2")));
            QVERIFY(!tab->cellRect().placed());
        }
    }

    // Rectangular cell selection, editing side (macOS
    // testDeleteOverACellRectEmptiesOnlyThoseCells,
    // testDeleteOverACellRectIsASingleUndoStep,
    // testTypingOverACellRectClearsItAndTypesIntoTheFirstCell,
    // testCopyOfACellRectIsRectangularMarkdownAndTSV,
    // testBoldAppliesToEveryCellOfARect,
    // testBoldStillBeepsWhenTheRectReachesIntoTheHeaderRow,
    // testBlockCommandsStillRefuseOverARect).
    void cellRectEditing()
    {
        const QString grid = QStringLiteral(
            "| A | B | C |\n| --- | --- | --- |\n| a1 | b1 | c1 |\n| a2 | b2 | c2 |");
        const QString gridMd = grid + QLatin1Char('\n');
        // Build the (1,1)-(2,2) rect over b1..c2.
        auto makeRect = [&grid](void) {
            auto tab = makeTab(grid);
            cursorInCell(tab.get(), QStringLiteral("b1"));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            pressKey(tab.get(), Qt::Key_Right, Qt::ShiftModifier);
            return tab;
        };

        // Delete empties only the rect's cells, as one undo step.
        {
            auto tab = makeRect();
            pressKey(tab.get(), Qt::Key_Delete);
            QCOMPARE(markdownOf(tab.get()), QStringLiteral(
                "| A | B | C |\n| --- | --- | --- |\n| a1 |  |  |\n| a2 |  |  |\n"));
            QVERIFY(!tab->cellRect().placed());
            tab->undo();
            QCOMPARE(markdownOf(tab.get()), gridMd);
        }
        // Typing clears the rect and types into the first cell.
        {
            auto tab = makeTab(grid);
            QVERIFY(cursorInCell(tab.get(), QStringLiteral("a1")));
            pressKey(tab.get(), Qt::Key_Down, Qt::ShiftModifier);
            pressKey(tab.get(), Qt::Key_Right, Qt::ShiftModifier);
            pressKey(tab.get(), Qt::Key_X);
            QCOMPARE(markdownOf(tab.get()), QStringLiteral(
                "| A | B | C |\n| --- | --- | --- |\n| x |  | c1 |\n|  |  | c2 |\n"));
        }
        // Copy writes TSV plus a GFM table; the document is unchanged.
        {
            auto tab = makeRect();
            pressKey(tab.get(), Qt::Key_C, Qt::ControlModifier);
            const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
            QCOMPARE(mime->text(), QStringLiteral("b1\tc1\nb2\tc2"));
            QCOMPARE(QString::fromUtf8(mime->data(QStringLiteral("text/markdown"))),
                     QStringLiteral("| b1 | c1 |\n| --- | --- |\n| b2 | c2 |"));
            QCOMPARE(markdownOf(tab.get()), gridMd);
            QVERIFY(tab->cellRect().multiCell());
        }
        // Cut writes the payload and empties the cells.
        {
            auto tab = makeRect();
            pressKey(tab.get(), Qt::Key_X, Qt::ControlModifier);
            const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
            QCOMPARE(mime->text(), QStringLiteral("b1\tc1\nb2\tc2"));
            QCOMPARE(markdownOf(tab.get()), QStringLiteral(
                "| A | B | C |\n| --- | --- | --- |\n| a1 |  |  |\n| a2 |  |  |\n"));
            QVERIFY(!tab->cellRect().placed());
        }
        // Bold applies to every cell of the rect; it beeps when the rect
        // reaches into the header row.
        {
            auto tab = makeRect();
            Editing::applyCommand(tab.get(), QStringLiteral("bold"), &tab->cellRect());
            QCOMPARE(markdownOf(tab.get()), QStringLiteral(
                "| A | B | C |\n| --- | --- | --- |\n"
                "| a1 | **b1** | **c1** |\n| a2 | **b2** | **c2** |\n"));

            auto tab2 = makeTab(grid);
            QVERIFY(cursorInCell(tab2.get(), QStringLiteral("B")));
            pressKey(tab2.get(), Qt::Key_Down, Qt::ShiftModifier);
            pressKey(tab2.get(), Qt::Key_Right, Qt::ShiftModifier);
            const QString before = markdownOf(tab2.get());
            Editing::applyCommand(tab2.get(), QStringLiteral("bold"), &tab2->cellRect());
            QCOMPARE(markdownOf(tab2.get()), before);
        }
        // Block commands are refused over a rect.
        {
            auto tab = makeRect();
            const QString before = markdownOf(tab.get());
            Editing::applyCommand(tab.get(), QStringLiteral("quote"), &tab->cellRect());
            Editing::applyCommand(tab.get(), QStringLiteral("divider"), &tab->cellRect());
            Editing::applyCommand(tab.get(), QStringLiteral("heading:2"), &tab->cellRect());
            QCOMPARE(markdownOf(tab.get()), before);
        }
    }
};

QTEST_MAIN(TableEditingTest)
#include "TableEditingTest.moc"
