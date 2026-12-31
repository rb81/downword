#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Properties.h"

#include <QScrollBar>
#include <QTest>
#include <QTextEdit>
#include <QTextTable>
#include <QClipboard>
#include <QMimeData>

// After any edit, the live document must be laid out exactly like a fresh
// render of the same Markdown, and the incremental layout like a full one.
class LayoutTest : public QObject
{
    Q_OBJECT

    static bool isBlank(const md::DocumentLayout::Node &n)
    {
        return !n.table && n.kind == md::Block::Paragraph && n.block.length() == 1
            && n.block.blockFormat().property(md::BlockPath).toStringList().isEmpty();
    }

    // One entry per object: kind, horizontal extent, height and the gap above.
    // Markdown has no blank lines, so they are left out unless asked for.
    static QStringList layoutOf(QTextDocument *doc, bool blanks = false)
    {
        QStringList out;
        bool afterBlank = false;
        for (const md::DocumentLayout::Node &n : md::DocumentLayout::of(doc)->nodes()) {
            const bool blank = isBlank(n);
            if (n.hidden || (blank && !blanks)) {
                afterBlank |= !n.hidden;
                continue;
            }
            out << QStringLiteral("%1 x%2 w%3 h%4 g%5").arg(n.kind).arg(n.rect.x()).arg(n.rect.width())
                       .arg(n.rect.height()).arg(afterBlank ? QStringLiteral("-") : QString::number(n.gap));
            if (blanks)
                out.last() += QStringLiteral(" y%1").arg(n.rect.y());
            afterBlank = false;
        }
        return out;
    }

    static std::unique_ptr<QTextEdit> makeEditor(const QString &source)
    {
        auto editor = std::make_unique<QTextEdit>();
        md::renderToDocument(md::parseDocument(source), editor->document(),
                             md::RenderStyle::system());
        return editor;
    }

    // Key-driven scenarios run through the real DocumentTab (Enter/Tab/
    // Backspace behaviors live in its keyPressEvent).
    static std::unique_ptr<DocumentTab> makeTab(const QString &source)
    {
        auto tab = std::make_unique<DocumentTab>();
        md::renderToDocument(md::parseDocument(source), tab->document(),
                             md::RenderStyle::system());
        tab->show();
        return tab;
    }

    static void compareWithFresh(QTextEdit *editor, const char *what)
    {
        QTextDocument *doc = editor->document();
        const QStringList incremental = layoutOf(doc, true);
        doc->markContentsDirty(0, doc->characterCount());
        QVERIFY2(incremental == layoutOf(doc, true), what);

        QTextDocument fresh;
        fresh.setUndoRedoEnabled(false);
        fresh.setDocumentMargin(doc->documentMargin());
        md::renderToDocument(md::documentToModel(doc), &fresh, md::RenderStyle::system());
        fresh.documentLayout()->setPaintDevice(doc->documentLayout()->paintDevice());
        fresh.setPageSize(doc->pageSize());
        QStringList live = layoutOf(doc), expected = layoutOf(&fresh);
        for (int i = 0; i < qMin(live.size(), expected.size()); ++i) // no pair to compare after a blank line
            if (live[i].endsWith(QLatin1String("g-")))
                expected[i] = expected[i].left(expected[i].lastIndexOf(QLatin1Char('g'))) + QStringLiteral("g-");
        if (live != expected)
            qWarning().noquote() << what << "\nlive:\n" << live.join(QLatin1Char('\n')) << "\nfresh:\n"
                                 << expected.join(QLatin1Char('\n'));
        QVERIFY2(live == expected, what);
    }

    static void selectBlocks(QTextEdit *e, const QString &from, const QString &to)
    {
        QTextBlock first, last;
        for (QTextBlock b = e->document()->begin(); b.isValid(); b = b.next()) {
            if (!first.isValid() && b.text().contains(from))
                first = b;
            if (b.text().contains(to)) {
                last = b;
                break;
            }
        }
        QTextCursor c(e->document());
        c.setPosition(first.position());
        c.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        e->setTextCursor(c);
    }

    static bool cursorInBlock(QTextEdit *e, const QString &needle, int offset = 0)
    {
        for (QTextBlock b = e->document()->begin(); b.isValid(); b = b.next()) {
            if (b.text().contains(needle)) {
                QTextCursor c(b);
                c.movePosition(QTextCursor::StartOfBlock);
                c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, offset);
                e->setTextCursor(c);
                return true;
            }
        }
        return false;
    }

    static void pasteMarkdown(QTextEdit *e, const QString &markdown)
    {
        auto *mime = new QMimeData;
        mime->setData(QStringLiteral("text/markdown"), markdown.toUtf8());
        mime->setText(markdown);
        QGuiApplication::clipboard()->setMimeData(mime);
        Editing::handlePasteKey(e);
        QGuiApplication::clipboard()->clear();
    }

    // Paragraphs, heading, tight list, quote run, code block, divider,
    // table — every node kind the spacing matrix distinguishes.
    static QString diverse()
    {
        return QStringLiteral("Para one alpha beta.\n\n"
                              "## Heading two\n\n"
                              "Para three gamma delta.\n\n"
                              "- item one\n- item two\n- item three\n\n"
                              "> quoted line one\n> quoted line two\n> quoted line three\n\n"
                              "```cpp\nauto x = 1;\nreturn x;\n```\n\n"
                              "Para four epsilon zeta.\n\n"
                              "---\n\n"
                              "| a | b |\n| --- | --- |\n| 1 | 2 |\n\n"
                              "Para five eta theta.\n");
    }

private slots:
    void quoteToggles()
    {
        {
            auto e = makeEditor(diverse());
            selectBlocks(e.get(), "Para three", "Para three");
            Editing::toggleQuote(e.get());
            compareWithFresh(e.get(), "toggleQuote mid paragraph");
        }
        {
            auto e = makeEditor(diverse());
            selectBlocks(e.get(), "quoted line three", "Para four");
            Editing::toggleQuote(e.get());
            compareWithFresh(e.get(), "toggleQuote across quote edge");
        }
        {
            auto e = makeEditor(diverse());
            selectBlocks(e.get(), "quoted line two", "quoted line two");
            Editing::toggleQuote(e.get());
            compareWithFresh(e.get(), "toggleQuote splits quote run");
        }
    }

    void codeToggles()
    {
        {
            auto e = makeEditor(diverse());
            selectBlocks(e.get(), "Para one", "Heading two");
            Editing::toggleCodeBlock(e.get());
            compareWithFresh(e.get(), "toggleCodeBlock on two blocks");
        }
        {
            auto e = makeEditor(diverse());
            selectBlocks(e.get(), "auto x = 1;", "return x;");
            Editing::toggleCodeBlock(e.get());
            compareWithFresh(e.get(), "toggleCodeBlock off");
        }
        {
            // Extraction from a list: the item leaves the list, the marker
            // prefix is removed, and the tail renumbers — margins must
            // still match a fresh render of the result.
            auto e = makeEditor(QStringLiteral("- item one\n- item two\n- item three\n\ntail para\n"));
            selectBlocks(e.get(), "item two", "item two");
            Editing::toggleCodeBlock(e.get());
            compareWithFresh(e.get(), "toggleCodeBlock extracts list item");
        }
        {
            auto e = makeEditor(QStringLiteral("1. alpha\n2. beta\n3. gamma\n"));
            selectBlocks(e.get(), "beta", "beta");
            Editing::toggleCodeBlock(e.get());
            compareWithFresh(e.get(), "toggleCodeBlock extracts numbered item");
        }
    }

    void listToggles()
    {
        auto e = makeEditor(diverse());
        selectBlocks(e.get(), "Para one", "Para three");
        Editing::applyCommand(e.get(), QStringLiteral("list-bullet"));
        compareWithFresh(e.get(), "toggleList bullet on");
        Editing::applyCommand(e.get(), QStringLiteral("list-numbered"));
        compareWithFresh(e.get(), "toggleList renumber");
        Editing::applyCommand(e.get(), QStringLiteral("list-bullet"));
        compareWithFresh(e.get(), "toggleList off");
    }

    void boxesKeepTheirPaddingAcrossPages()
    {
        QStringList code, quote;
        for (int i = 0; i < 60; ++i) {
            code << QStringLiteral("line %1").arg(i);
            quote << QStringLiteral("> text %1").arg(i);
        }
        const auto check = [](const QString &source, qreal pad) {
            const qreal page = 400;
            QTextDocument doc;
            doc.setDocumentMargin(0);
            md::renderToDocument(md::parseDocument(source), &doc, md::RenderStyle::system());
            doc.setPageSize(QSizeF(500, page));
            QVERIFY(doc.pageCount() > 2);
            for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
                const QRectF r = doc.documentLayout()->blockBoundingRect(b);
                const qreal top = r.top() - std::floor(r.center().y() / page) * page;
                QVERIFY2(top >= pad - 1 && top + r.height() <= page - pad + 1, qPrintable(b.text()));
            }
        };
        const md::RenderStyle style = md::RenderStyle::system();
        check(QStringLiteral("```\n%1\n```\n").arg(code.join(QLatin1Char('\n'))), style.codeBlockPadding);
        check(quote.join(QStringLiteral("\n>\n")) + QLatin1Char('\n'), style.blockquotePadding);
    }

    void listAcrossQuoteEdge()
    {
        auto e = makeEditor(QStringLiteral("> quoted\n\nfirst\n\nsecond\n"));
        e->selectAll();
        Editing::applyCommand(e.get(), QStringLiteral("list-bullet"));
        compareWithFresh(e.get(), "list across a quote edge");
    }

    void headingToggles()
    {
        auto e = makeEditor(diverse());
        selectBlocks(e.get(), "Para three", "Para three");
        Editing::setHeadingLevel(e.get(), 3);
        compareWithFresh(e.get(), "setHeadingLevel 3");
        Editing::setHeadingLevel(e.get(), 0);
        compareWithFresh(e.get(), "setHeadingLevel back to body");
    }

    void headingOnListItem()
    {
        auto e = makeEditor(diverse());
        selectBlocks(e.get(), "item two", "item two");
        Editing::setHeadingLevel(e.get(), 2);
        compareWithFresh(e.get(), "heading on list item");
    }

    void listOnQuotedParagraph()
    {
        auto e = makeEditor(diverse());
        selectBlocks(e.get(), "quoted line two", "quoted line two");
        Editing::applyCommand(e.get(), QStringLiteral("list-bullet"));
        compareWithFresh(e.get(), "toggleList on quoted paragraph");
    }

    void dividers()
    {
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "Para three", 5);
            Editing::insertDivider(e.get());
            compareWithFresh(e.get(), "insertDivider mid paragraph");
        }
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "Para one", 0);
            Editing::insertDivider(e.get());
            compareWithFresh(e.get(), "insertDivider at doc start");
        }
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "quoted line two", 3);
            Editing::insertDivider(e.get());
            compareWithFresh(e.get(), "insertDivider inside quote");
        }
    }

    void dividerAtDocumentEnd()
    {
        // The line after a trailing divider is a real line the caret sits
        // on, so the divider spaces to it and typing there moves nothing.
        auto e = makeEditor(diverse());
        QTextCursor c = e->textCursor();
        c.movePosition(QTextCursor::End);
        e->setTextCursor(c);
        Editing::insertDivider(e.get());
        const QStringList before = layoutOf(e->document(), true);
        e->textCursor().insertText(QStringLiteral("x"));
        QCOMPARE(layoutOf(e->document(), true), before);
    }

    void tables()
    {
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "Para four", 0);
            Editing::insertTable(e.get(), 2, 2);
            compareWithFresh(e.get(), "insertTable at block start");
        }
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "quoted line two", 3);
            Editing::insertTable(e.get(), 2, 3);
            compareWithFresh(e.get(), "insertTable inside quote");
        }
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "item two", 2);
            Editing::insertTable(e.get(), 3, 2);
            compareWithFresh(e.get(), "insertTable inside list item");
        }
        {
            // Cursor at a block's end also strands a split remnant below
            // the table; it must be removed so the next block sits directly
            // under the table, as a fresh render produces.
            auto e = makeEditor(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            QTextCursor c = e->textCursor();
            c.setPosition(3);
            e->setTextCursor(c);
            Editing::insertTable(e.get(), 2, 2);
            compareWithFresh(e.get(), "insertTable at block end");
        }
        {
            // Document start: the remnant above the table owns the frame's
            // beginning marker and stays (as at render time); the hint range
            // must not swallow it.
            auto e = makeEditor(QStringLiteral("aaa\n\nbbb\n"));
            QTextCursor c = e->textCursor();
            c.setPosition(0);
            e->setTextCursor(c);
            Editing::insertTable(e.get(), 2, 2);
            compareWithFresh(e.get(), "insertTable at document start");
        }
        {
            // Right after an existing table: the previous-block move is
            // refused (previous frame is a table), the remnant above stays.
            auto e = makeEditor(QStringLiteral("| a |\n| --- |\n| 1 |\n\nbbb\n"));
            cursorInBlock(e.get(), "bbb", 0);
            Editing::insertTable(e.get(), 2, 2);
            compareWithFresh(e.get(), "insertTable after existing table");
        }
    }

    void pastes()
    {
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "Para three", 4);
            pasteMarkdown(e.get(), QStringLiteral(
                "Pasted first para.\n\n- pasted item a\n- pasted item b\n\n> pasted quote\n\n"
                "| x | y |\n| --- | --- |\n| 7 | 8 |\n\nPasted last para.\n"));
            compareWithFresh(e.get(), "paste multi-block mid-text");
        }
        {
            auto e = makeEditor(QStringLiteral("Only para here.\n\n\n\nTail para.\n"));
            cursorInBlock(e.get(), "Tail para", 0);
            QTextCursor c = e->textCursor();
            c.movePosition(QTextCursor::PreviousBlock);
            e->setTextCursor(c);
            pasteMarkdown(e.get(), QStringLiteral("## Pasted heading\n\nPasted body text.\n"));
            compareWithFresh(e.get(), "paste into empty paragraph");
        }
        {
            auto e = makeEditor(diverse());
            cursorInBlock(e.get(), "item two", 99);
            pasteMarkdown(e.get(), QStringLiteral("pasted para one\n\npasted para two\n"));
            compareWithFresh(e.get(), "paste at list item end");
        }
        {
            // Two tables in one fragment: every inserted frame needs its
            // hint, and the second table's positions shift after the first.
            auto e = makeEditor(QStringLiteral("aaa\n\nbbb\n"));
            cursorInBlock(e.get(), "bbb", 0);
            pasteMarkdown(e.get(), QStringLiteral(
                "| x |\n| --- |\n| 1 |\n\nmid para\n\n| y |\n| --- |\n| 2 |\n"));
            compareWithFresh(e.get(), "paste two tables");
        }
    }

    void undoRedoKeepsLayout()
    {
        auto e = makeEditor(diverse());
        const QStringList original = layoutOf(e->document(), true);
        selectBlocks(e.get(), "Para three", "Para three");
        Editing::toggleQuote(e.get());
        const QStringList quoted = layoutOf(e->document(), true);
        e->undo();
        QCOMPARE(layoutOf(e->document(), true), original);
        e->redo();
        QCOMPARE(layoutOf(e->document(), true), quoted);
    }

    void enterSplits()
    {
        // Mid-text split before a heading: the first half inherits the old
        // pair's margin (heading emphasis) but its new neighbour is body.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n## Head\n\nccc\n"));
            cursorInBlock(tab.get(), "aaa", 1);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter mid paragraph before heading");
        }
        // At a paragraph's end: the new remnant is path-less empty and
        // inherits the split block's margin — it must be zeroed.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n"));
            cursorInBlock(tab.get(), "aaa", 99);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter at paragraph end");
        }
        // Document end: the remnant is the last block; the paragraph above
        // takes the document-end after-spacing.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n"));
            QTextCursor c = tab->textCursor();
            c.movePosition(QTextCursor::End);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter at document end");
        }
        // Heading fixup: the new block becomes body text.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n## Head\n\nccc\n"));
            cursorInBlock(tab.get(), "Head", 2);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter mid heading");
        }
        // List continuation: the new item joins the list group.
        {
            auto tab = makeTab(diverse());
            cursorInBlock(tab.get(), "item two", 3);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter mid list item");
        }
        // Empty list item exits the list (prefix removed, path cleared).
        {
            auto tab = makeTab(QStringLiteral("- a\n- \n"));
            QTextCursor c = tab->textCursor();
            c.movePosition(QTextCursor::End);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter on empty list item exits");
        }
        // Quote continuation.
        {
            auto tab = makeTab(QStringLiteral("> q one\n> q two\n\ntail\n"));
            cursorInBlock(tab.get(), "q one", 2);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter mid quote line");
        }
        // Code block, mid line: the split stays inside the run.
        {
            auto tab = makeTab(QStringLiteral("```\nline one\nline two\n```\n\ntail\n"));
            cursorInBlock(tab.get(), "line one", 4);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter mid code line");
        }
        // Code block, end of the LAST line: the new line inherits the run's
        // outer bottom margin; the old last line must drop to zero.
        {
            auto tab = makeTab(QStringLiteral("```\nline one\nline two\n```\n\ntail\n"));
            cursorInBlock(tab.get(), "line two", 99);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter at code run end");
        }
        // Enter with a selection: default behavior, wrapped.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            QTextCursor c = tab->textCursor();
            c.setPosition(1);
            c.setPosition(6, QTextCursor::KeepAnchor);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            compareWithFresh(tab.get(), "enter with selection");
        }
    }

    void tabIndentOutdent()
    {
        {
            auto tab = makeTab(QStringLiteral("- alpha\n- beta\n- gamma\n"));
            cursorInBlock(tab.get(), "beta", 2);
            QTest::keyClick(tab.get(), Qt::Key_Tab);
            compareWithFresh(tab.get(), "tab indent middle item");
            QTest::keyClick(tab.get(), Qt::Key_Backtab);
            compareWithFresh(tab.get(), "shift-tab outdent back");
        }
        // Numbered list: indent renumbers.
        {
            auto tab = makeTab(QStringLiteral("1. alpha\n2. beta\n3. gamma\n"));
            cursorInBlock(tab.get(), "gamma", 2);
            QTest::keyClick(tab.get(), Qt::Key_Tab);
            compareWithFresh(tab.get(), "tab indent numbered item");
        }
        // Indent joins the previous sibling's trailing nested list.
        {
            auto tab = makeTab(QStringLiteral("- alpha\n  - nested\n- beta\n"));
            cursorInBlock(tab.get(), "beta", 2);
            QTest::keyClick(tab.get(), Qt::Key_Tab);
            compareWithFresh(tab.get(), "tab indent joins nested list");
        }
    }

    void boundaryJoins()
    {
        // Backspace at a body block's start joins into the previous block.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            cursorInBlock(tab.get(), "bbb", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace joins body into body");
        }
        // Heading joins into body: the survivor's style wins.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n## Head\n\nccc\n"));
            cursorInBlock(tab.get(), "Head", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace joins heading into body");
        }
        // Forward delete at a block's end joins the next block in.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n## Head\n\nccc\n"));
            cursorInBlock(tab.get(), "aaa", 99);
            QTest::keyClick(tab.get(), Qt::Key_Delete);
            compareWithFresh(tab.get(), "forward delete joins heading into body");
        }
        // Divider deleted whole from the following block's start.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n---\n\nbbb\n"));
            cursorInBlock(tab.get(), "bbb", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace deletes previous divider");
        }
        // Divider deleted whole from the preceding block's end.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n---\n\nbbb\n"));
            cursorInBlock(tab.get(), "aaa", 99);
            QTest::keyClick(tab.get(), Qt::Key_Delete);
            compareWithFresh(tab.get(), "forward delete removes next divider");
        }
        // Code run start: the whole run converts to body paragraphs — a
        // long contiguous changed region the scoped walk must cross.
        {
            auto tab = makeTab(QStringLiteral("```\nline one\nline two\nline three\n```\n\ntail\n"));
            cursorInBlock(tab.get(), "line one", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace converts code run to body");
        }
        // Quote run start: one quote level drops off the first line.
        {
            auto tab = makeTab(QStringLiteral("> q one\n> q two\n\ntail\n"));
            cursorInBlock(tab.get(), "q one", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace exits quote run start");
        }
        // List marker zone: top-level item exits the list.
        {
            auto tab = makeTab(QStringLiteral("- alpha\n- beta\n"));
            cursorInBlock(tab.get(), "beta", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace in marker zone exits list");
        }
        // Join across a table: backspace at the block after a table steps
        // the caret into the last cell (no document change).
        {
            auto tab = makeTab(QStringLiteral("| h |\n| --- |\n| c |\n\ntail\n"));
            cursorInBlock(tab.get(), "tail", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace after table steps into cell");
        }
    }

    void selectionDeletes()
    {
        // Default path: selection across two paragraphs.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            QTextCursor c = tab->textCursor();
            c.setPosition(1);
            c.setPosition(6, QTextCursor::KeepAnchor);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "selection delete across paragraphs");
        }
        // Selection ending at a divider: the divider is deleted whole.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n---\n\nbbb\n"));
            QTextCursor c = tab->textCursor();
            c.setPosition(1);
            c.setPosition(5, QTextCursor::KeepAnchor); // aaa + separator
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "selection delete touching divider");
        }
        // Cut across blocks (Ctrl+X): copy + normalized delete, one step.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            QTextCursor c = tab->textCursor();
            c.setPosition(1);
            c.setPosition(6, QTextCursor::KeepAnchor);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_X, Qt::ControlModifier);
            compareWithFresh(tab.get(), "cut across paragraphs");
        }
        // Cut with a selection the normalizer handles (marker zone).
        {
            auto tab = makeTab(QStringLiteral("- alpha\n- beta\n"));
            QTextBlock second;
            for (QTextBlock b = tab->document()->begin(); b.isValid(); b = b.next())
                if (b.text().contains(QStringLiteral("beta")))
                    second = b;
            QTextCursor c = tab->textCursor();
            c.setPosition(second.position());
            c.setPosition(second.position() + 2, QTextCursor::KeepAnchor);
            tab->setTextCursor(c);
            QTest::keyClick(tab.get(), Qt::Key_X, Qt::ControlModifier);
            compareWithFresh(tab.get(), "cut in marker zone");
        }
    }

    void defaultDeletes()
    {
        // Mid-block backspace: no structural change; the scoped pass is a
        // no-op but must not corrupt anything.
        {
            auto tab = makeTab(diverse());
            cursorInBlock(tab.get(), "Para three", 4);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "mid-block backspace");
        }
        // Backspace emptying a path-less paragraph: it becomes
        // spacing-invisible and its inherited margin must be zeroed.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nb\n\nccc\n"));
            cursorInBlock(tab.get(), "b", 1);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            compareWithFresh(tab.get(), "backspace emptying a paragraph");
        }
        // Forward delete at a block end with no handler case: default join.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n"));
            cursorInBlock(tab.get(), "aaa", 99);
            QTest::keyClick(tab.get(), Qt::Key_Delete);
            compareWithFresh(tab.get(), "forward delete default join");
        }
    }

    void undoRedoKeyPaths()
    {
        // Enter: split + respace are one undo step.
        {
            auto tab = makeTab(diverse());
            const QStringList original = layoutOf(tab->document(), true);
            cursorInBlock(tab.get(), "item two", 3);
            QTest::keyClick(tab.get(), Qt::Key_Return);
            const QStringList after = layoutOf(tab->document(), true);
            tab->undo();
            QCOMPARE(layoutOf(tab->document(), true), original);
            tab->redo();
            QCOMPARE(layoutOf(tab->document(), true), after);
        }
        // Tab indent: one undo step.
        {
            auto tab = makeTab(QStringLiteral("- alpha\n- beta\n- gamma\n"));
            const QStringList original = layoutOf(tab->document(), true);
            cursorInBlock(tab.get(), "beta", 2);
            QTest::keyClick(tab.get(), Qt::Key_Tab);
            const QStringList after = layoutOf(tab->document(), true);
            tab->undo();
            QCOMPARE(layoutOf(tab->document(), true), original);
            tab->redo();
            QCOMPARE(layoutOf(tab->document(), true), after);
        }
        // Boundary join: one undo step.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\n## Head\n\nccc\n"));
            const QStringList original = layoutOf(tab->document(), true);
            cursorInBlock(tab.get(), "Head", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            const QStringList after = layoutOf(tab->document(), true);
            tab->undo();
            QCOMPARE(layoutOf(tab->document(), true), original);
            tab->redo();
            QCOMPARE(layoutOf(tab->document(), true), after);
        }
        // Default-wrapped delete: one undo step.
        {
            auto tab = makeTab(QStringLiteral("aaa\n\nbbb\n\nccc\n"));
            const QStringList original = layoutOf(tab->document(), true);
            cursorInBlock(tab.get(), "bbb", 0);
            QTest::keyClick(tab.get(), Qt::Key_Backspace);
            const QStringList after = layoutOf(tab->document(), true);
            tab->undo();
            QCOMPARE(layoutOf(tab->document(), true), original);
            tab->redo();
            QCOMPARE(layoutOf(tab->document(), true), after);
        }
    }

    // Typing scrolls only as far as the caret needs, and never backwards.
    void enterAtTheEndKeepsThePlace()
    {
        QString filler;
        for (int i = 0; i < 40; ++i)
            filler += QStringLiteral("Paragraph %1\n\n").arg(i);
        for (const QString &tail : {QStringLiteral("last"), QStringLiteral("- item"),
                                    QStringLiteral("> quote"), QStringLiteral("```\ncode\n```"),
                                    QStringLiteral("# head")}) {
            auto tab = makeTab(filler + tail + QLatin1Char('\n'));
            tab->resize(900, 700);
            tab->show();
            QTest::qWait(30);
            tab->moveCursor(QTextCursor::End);
            QScrollBar *bar = tab->verticalScrollBar();
            int last = bar->value();
            QVERIFY(last > 0);
            bool backwards = false;
            connect(bar, &QScrollBar::valueChanged, tab.get(), [&](int value) {
                backwards |= value < last;
                last = value;
            });
            for (int i = 0; i < 6; ++i) {
                QTest::keyClick(tab.get(), Qt::Key_Return);
                QTest::qWait(5);
                QVERIFY2(!backwards, qPrintable(tail));
                QVERIFY2(tab->viewport()->rect().contains(tab->cursorRect()), qPrintable(tail));
            }
        }
    }

    // An edit whose caret is already in view leaves the scroll position alone.
    void editsInViewDoNotScroll()
    {
        QString source;
        for (int i = 0; i < 80; ++i)
            source += QStringLiteral("Paragraph %1\n\n").arg(i);
        auto tab = makeTab(source);
        tab->resize(900, 700);
        tab->show();
        QTest::qWait(30);
        QScrollBar *bar = tab->verticalScrollBar();
        bar->setValue(bar->maximum() / 2);
        const int place = bar->value();
        QTest::mouseClick(tab->viewport(), Qt::LeftButton, {}, tab->viewport()->rect().center());
        QCOMPARE(bar->value(), place);
        for (const Qt::Key key : {Qt::Key_Return, Qt::Key_A, Qt::Key_Backspace, Qt::Key_Backspace}) {
            QTest::keyClick(tab.get(), key);
            QTest::qWait(5);
            QCOMPARE(bar->value(), place);
        }
        tab->undo();
        QTest::qWait(5);
        QCOMPARE(bar->value(), place);
        tab->refreshTheme();
        QTest::qWait(5);
        QCOMPARE(bar->value(), place);
    }

    // The sheet's two side borders are the same width and color.
    void pageBordersMatch()
    {
        for (const int width : {900, 1000, 1111, 1280}) {
            auto tab = makeTab(QStringLiteral("text\n"));
            tab->resize(width, 700);
            tab->show();
            QTest::qWait(10);
            const QImage image = tab->viewport()->grab().toImage();
            const int y = image.height() / 2;
            const QRgb page = image.pixel(image.width() / 2, y);
            int left = image.width() / 2, right = left;
            while (left > 0 && image.pixel(left, y) == page)
                --left;
            while (right < image.width() - 1 && image.pixel(right, y) == page)
                ++right;
            QVERIFY(image.pixel(left, y) != page);
            QCOMPARE(image.pixel(left, y), image.pixel(right, y));
        }
    }
};

QTEST_MAIN(LayoutTest)
#include "LayoutTest.moc"
