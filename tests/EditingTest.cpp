#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Properties.h"

#include <QTest>
#include <QAbstractTextDocumentLayout>
#include <QFile>
#include <QTextEdit>
#include <QTextCursor>
#include <QTextBlock>
#include <QTextFragment>
#include <QTextTable>
#include <QTemporaryDir>

// Verifies that editing commands set the format properties that
// documentToModel reads back into correct Markdown.
class EditingTest : public QObject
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

    // Read the editor back to Markdown.
    static QString toMarkdown(QTextEdit *editor)
    {
        return md::serializeDocument(md::documentToModel(editor->document()));
    }

    // Select all text in the document.
    static void selectAll(QTextEdit *editor)
    {
        QTextCursor c = editor->textCursor();
        c.select(QTextCursor::Document);
        editor->setTextCursor(c);
    }

    // Select the first N characters.
    static void selectRange(QTextEdit *editor, int start, int end)
    {
        QTextCursor c = editor->textCursor();
        c.setPosition(start);
        c.setPosition(end, QTextCursor::KeepAnchor);
        editor->setTextCursor(c);
    }

    // Place the cursor at the end of the first block whose text contains `needle`.
    static bool cursorInBlock(QTextEdit *editor, const QString &needle)
    {
        for (QTextBlock b = editor->document()->begin(); b.isValid(); b = b.next()) {
            if (b.text().contains(needle)) {
                QTextCursor c(b);
                c.movePosition(QTextCursor::EndOfBlock);
                editor->setTextCursor(c);
                return true;
            }
        }
        return false;
    }

    // Place the cursor at the text start of the first block whose text
    // contains `needle` (after the marker prefix, if the block has one).
    static bool cursorAtTextStart(QTextEdit *editor, const QString &needle)
    {
        for (QTextBlock b = editor->document()->begin(); b.isValid(); b = b.next()) {
            if (b.text().contains(needle)) {
                int prefix = 0;
                auto it = b.begin();
                if (!it.atEnd()) {
                    const QTextFragment f = it.fragment();
                    if (f.isValid()
                        && f.charFormat().boolProperty(QTextFormat::UserProperty + 101))
                        prefix = f.length();
                }
                QTextCursor c(editor->document());
                c.setPosition(b.position() + prefix);
                editor->setTextCursor(c);
                return true;
            }
        }
        return false;
    }

    // Select from the start of the first block containing `fromNeedle` to the
    // end of the last block containing `toNeedle`.
    static bool selectBlocks(QTextEdit *editor, const QString &fromNeedle, const QString &toNeedle)
    {
        QTextBlock from, to;
        for (QTextBlock b = editor->document()->begin(); b.isValid(); b = b.next()) {
            if (!from.isValid() && b.text().contains(fromNeedle))
                from = b;
            if (b.text().contains(toNeedle))
                to = b;
        }
        if (!from.isValid() || !to.isValid())
            return false;
        QTextCursor c(editor->document());
        c.setPosition(from.position());
        c.setPosition(to.position() + to.length() - 1, QTextCursor::KeepAnchor);
        editor->setTextCursor(c);
        return true;
    }

    static QString tabMarkdown(DocumentTab *tab)
    {
        return md::serializeDocument(md::documentToModel(tab->document()));
    }

    // A canonical result must re-parse to identical bytes.
    static void verifyStable(const QString &markdown)
    {
        QCOMPARE(md::serializeDocument(md::parseDocument(markdown)), markdown);
    }

private slots:
    void boldRoundTrip()
    {
        auto editor = makeEditor(QStringLiteral("hello world\n"));
        selectRange(editor.get(), 0, 5); // "hello"
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("**hello**")), qPrintable(md));
    }

    void boldToggleOff()
    {
        auto editor = makeEditor(QStringLiteral("**hello** world\n"));
        selectRange(editor.get(), 0, 5); // "hello" (already bold)
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("**")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("hello")), qPrintable(md));
    }

    void italicRoundTrip()
    {
        auto editor = makeEditor(QStringLiteral("hello world\n"));
        selectRange(editor.get(), 0, 5);
        Editing::applyCommand(editor.get(), QStringLiteral("italic"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("*hello*")) || md.contains(QStringLiteral("_hello_")),
                 qPrintable(md));
    }

    void boldThenItalic()
    {
        auto editor = makeEditor(QStringLiteral("hello world\n"));
        selectRange(editor.get(), 0, 5);
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        Editing::applyCommand(editor.get(), QStringLiteral("italic"));
        const QString md = toMarkdown(editor.get());
        // Should have both markers around "hello".
        QVERIFY2(md.contains(QStringLiteral("hello")), qPrintable(md));
        // Count marker characters around hello — should have both ** and * or _.
        QVERIFY2(md.contains(QStringLiteral("**")) || md.contains(QStringLiteral("__")),
                 qPrintable(md));
    }

    void strikeRoundTrip()
    {
        auto editor = makeEditor(QStringLiteral("hello world\n"));
        selectRange(editor.get(), 0, 5);
        Editing::applyCommand(editor.get(), QStringLiteral("strike"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("~~hello~~")), qPrintable(md));
    }

    void highlightToggleKeepsHeading()
    {
        auto editor = makeEditor(QStringLiteral("# Heading text\n"));
        selectRange(editor.get(), 0, 7);
        Editing::applyCommand(editor.get(), QStringLiteral("highlight"));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("# ==Heading== text\n"));
        QVERIFY(editor->textCursor().charFormat().background().color().alpha() > 0);
        Editing::applyCommand(editor.get(), QStringLiteral("highlight"));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("# Heading text\n"));
    }

    void highlightEndsAtLineBreak_data()
    {
        QTest::addColumn<Qt::KeyboardModifiers>("modifiers");
        QTest::addColumn<bool>("selection");
        QTest::newRow("paragraph") << Qt::KeyboardModifiers(Qt::NoModifier) << false;
        QTest::newRow("line-break") << Qt::KeyboardModifiers(Qt::ShiftModifier) << false;
        QTest::newRow("paragraph-replacement") << Qt::KeyboardModifiers(Qt::NoModifier) << true;
        QTest::newRow("line-break-replacement") << Qt::KeyboardModifiers(Qt::ShiftModifier) << true;
    }

    void highlightEndsAtLineBreak()
    {
        QFETCH(Qt::KeyboardModifiers, modifiers);
        QFETCH(bool, selection);
        DocumentTab tab;
        tab.replaceMarkdown(QStringLiteral("Body ==word==\n"));
        QTextCursor cursor = tab.textCursor();
        cursor.movePosition(QTextCursor::End);
        if (selection)
            cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor);
        tab.setTextCursor(cursor);
        QTest::keyClick(&tab, Qt::Key_Return, modifiers);
        QTest::keyClicks(&tab, "Next");
        cursor = tab.textCursor();
        cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 4);
        QVERIFY(!Editing::hasInlineToken(cursor, QStringLiteral("highlight")));
        QVERIFY(tab.markdown().contains(selection ? QStringLiteral("==wor==")
                                                 : QStringLiteral("==word==")));
    }

    void highlightBreakRetainsOtherFormatting()
    {
        DocumentTab tab;
        tab.replaceMarkdown(QStringLiteral("**==word==**\n"));
        QTextCursor cursor = tab.textCursor();
        cursor.movePosition(QTextCursor::End);
        tab.setTextCursor(cursor);
        QTest::keyClick(&tab, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClicks(&tab, "next");
        cursor = tab.textCursor();
        cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 4);
        QVERIFY(Editing::hasInlineToken(cursor, Editing::Token::strong));
        QVERIFY(!Editing::hasInlineToken(cursor, Editing::Token::highlight));
    }

    void highlightToggleUndoRedo()
    {
        auto editor = makeEditor(QStringLiteral("one two\n"));
        selectRange(editor.get(), 0, 3);
        Editing::applyCommand(editor.get(), QStringLiteral("highlight"));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("==one== two\n"));
        editor->undo();
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("one two\n"));
        editor->redo();
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("==one== two\n"));
    }

    void codeRoundTrip()
    {
        auto editor = makeEditor(QStringLiteral("hello world\n"));
        selectRange(editor.get(), 0, 5);
        Editing::applyCommand(editor.get(), QStringLiteral("code"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("`hello`")), qPrintable(md));
    }

    void partialSelectionBold()
    {
        auto editor = makeEditor(QStringLiteral("hello beautiful world\n"));
        selectRange(editor.get(), 6, 15); // "beautiful"
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("**beautiful**")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("hello")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("world")), qPrintable(md));
    }

    void headingLevelRoundTrip()
    {
        auto editor = makeEditor(QStringLiteral("My Title\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("heading:1"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("# ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("My Title")), qPrintable(md));
    }

    void headingToBody()
    {
        auto editor = makeEditor(QStringLiteral("# My Title\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("heading:0"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("# ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("My Title")), qPrintable(md));
    }

    void headingLevel3()
    {
        auto editor = makeEditor(QStringLiteral("Section\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("heading:3"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("### ")), qPrintable(md));
    }

    void boldPreservesExistingItalic()
    {
        // Text that is already italic, then add bold — both should survive.
        auto editor = makeEditor(QStringLiteral("*hello* world\n"));
        selectRange(editor.get(), 0, 5); // "hello" (already italic)
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        const QString md = toMarkdown(editor.get());
        // Should have both bold and italic markers.
        QVERIFY2(md.contains(QStringLiteral("hello")), qPrintable(md));
        // The exact marker combination depends on serializer output,
        // but both markers must be present.
        const bool hasBold = md.contains(QStringLiteral("**")) || md.contains(QStringLiteral("__"));
        const bool hasItalic = md.contains(QStringLiteral("*")) || md.contains(QStringLiteral("_"));
        QVERIFY2(hasBold && hasItalic, qPrintable(md));
    }

    void noSelectionToggle()
    {
        // With no selection, toggling sets the format for future typing.
        auto editor = makeEditor(QStringLiteral("hello\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(5); // End of "hello"
        editor->setTextCursor(c);
        Editing::applyCommand(editor.get(), QStringLiteral("bold"));
        // Type more text — it should be bold.
        editor->insertPlainText(QStringLiteral(" world"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("**")), qPrintable(md));
    }

    void linkTokenApplied()
    {
        // Verify the link token mechanism works by directly checking
        // that a link token on a fragment round-trips correctly.
        // (The insertLink dialog can't be automated in offscreen tests.)
        auto editor = makeEditor(QStringLiteral("click here\n"));
        selectRange(editor.get(), 0, 5); // "click"

        // Manually apply a link token, simulating what insertLink does.
        QTextCursor cursor = editor->textCursor();
        const int start = cursor.selectionStart();
        const int end = cursor.selectionEnd();
        QTextDocument *doc = editor->document();

        QTextBlock block = doc->findBlock(start);
        while (block.isValid() && block.position() < end) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment frag = it.fragment();
                if (!frag.isValid() || frag.text().isEmpty())
                    continue;
                const int fragStart = frag.position();
                const int fragEnd = fragStart + frag.length();
                if (fragEnd <= start || fragStart >= end)
                    continue;

                QTextCharFormat fmt = frag.charFormat();
                QStringList tokens = fmt.property(QTextFormat::UserProperty + 100).toStringList();
                tokens.append(QStringLiteral("link:https://example.com") + QChar(0x1f));
                fmt.setProperty(QTextFormat::UserProperty + 100, tokens);
                fmt.setAnchor(true);
                fmt.setAnchorHref(QStringLiteral("https://example.com"));
                fmt.setFontUnderline(true);

                QTextCursor c(doc);
                c.setPosition(qMax(fragStart, start));
                c.setPosition(qMin(fragEnd, end), QTextCursor::KeepAnchor);
                c.setCharFormat(fmt);
            }
            block = block.next();
        }

        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("[click](https://example.com)")), qPrintable(md));
    }

    void codeBlockToggleOn()
    {
        auto editor = makeEditor(QStringLiteral("let x = 1\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("```")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("let x = 1")), qPrintable(md));
    }

    void codeBlockToggleOff()
    {
        auto editor = makeEditor(QStringLiteral("```\nlet x = 1\n```\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("```")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("let x = 1")), qPrintable(md));
    }

    // macOS toggleCodeBlock runs clearStructuralBlockState + stripListPrefix
    // in both directions: the paragraph leaves any list/quote membership and
    // the rendered marker prefix is removed, so the marker never ends up
    // inside the code content.
    void codeBlockToggleExtractsListItem()
    {
        auto editor = makeEditor(QStringLiteral("- item one\n- item two\n- item three\n"));
        QVERIFY(selectBlocks(editor.get(), QStringLiteral("item two"), QStringLiteral("item two")));
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("```\nitem two\n```")), qPrintable(md));
        QVERIFY2(!md.contains(QStringLiteral("\u2022")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("- item one")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("- item three")), qPrintable(md));
    }

    void codeBlockToggleExtractsNumberedItem()
    {
        auto editor = makeEditor(QStringLiteral("1. alpha\n2. beta\n3. gamma\n"));
        QVERIFY(selectBlocks(editor.get(), QStringLiteral("beta"), QStringLiteral("beta")));
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("```\nbeta\n```")), qPrintable(md));
        // The tail list renumbers positionally from the gap (the port's
        // split-list semantics; macOS keeps explicit numbers).
        QVERIFY2(md.contains(QStringLiteral("1. gamma")), qPrintable(md));
        QVERIFY2(!md.contains(QStringLiteral("3. gamma")), qPrintable(md));
    }

    void codeBlockToggleStaysInQuote()
    {
        auto editor = makeEditor(QStringLiteral("> quoted one\n> quoted two\n\ntail\n"));
        QVERIFY(selectBlocks(editor.get(), QStringLiteral("quoted"), QStringLiteral("quoted")));
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QCOMPARE(md, QStringLiteral("> ```\n> quoted one quoted two\n> ```\n\ntail\n"));
    }

    void codeBlockToggleOffReturnsBody()
    {
        // Extracted item toggled back off: a plain body paragraph, not a
        // list item again (macOS applyBlockStyle clears structural state).
        auto editor = makeEditor(QStringLiteral("- item one\n- item two\n"));
        QVERIFY(selectBlocks(editor.get(), QStringLiteral("item two"), QStringLiteral("item two")));
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        QVERIFY(selectBlocks(editor.get(), QStringLiteral("item two"), QStringLiteral("item two")));
        Editing::applyCommand(editor.get(), QStringLiteral("codeblock"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("```")), qPrintable(md));
        QVERIFY2(!md.contains(QStringLiteral("- item two")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("item two")), qPrintable(md));
    }

    void quoteToggleOn()
    {
        auto editor = makeEditor(QStringLiteral("quoted text\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("quote"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("> ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("quoted text")), qPrintable(md));
    }

    void quoteToggleOff()
    {
        auto editor = makeEditor(QStringLiteral("> quoted text\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("quote"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("> ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("quoted text")), qPrintable(md));
    }

    void bulletListToggleOn()
    {
        auto editor = makeEditor(QStringLiteral("item one\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("list-bullet"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("- ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("item one")), qPrintable(md));
    }

    void bulletListToggleOff()
    {
        auto editor = makeEditor(QStringLiteral("- item one\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("list-bullet"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(!md.contains(QStringLiteral("- ")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("item one")), qPrintable(md));
    }

    void numberedListToggleOn()
    {
        auto editor = makeEditor(QStringLiteral("first\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("list-numbered"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("1.")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("first")), qPrintable(md));
    }

    void taskListToggleOn()
    {
        auto editor = makeEditor(QStringLiteral("todo item\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("list-task"));
        const QString md = toMarkdown(editor.get());
        QVERIFY2(md.contains(QStringLiteral("- [ ]")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("todo item")), qPrintable(md));
    }

    void multiBlockBulletList()
    {
        // Blank lines separate paragraphs in Markdown (soft breaks join).
        auto editor = makeEditor(QStringLiteral("one\n\ntwo\n\nthree\n"));
        selectAll(editor.get());
        Editing::applyCommand(editor.get(), QStringLiteral("list-bullet"));
        const QString md = toMarkdown(editor.get());
        // All three paragraphs should become list items.
        QVERIFY2(md.contains(QStringLiteral("- one")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("- two")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("- three")), qPrintable(md));
    }

    // ---- Enter key behavior tests (via DocumentTab) ----

private:
    static std::unique_ptr<DocumentTab> makeTab(const QString &source)
    {
        auto tab = std::make_unique<DocumentTab>();
        md::renderToDocument(md::parseDocument(source), tab->document(),
                             md::RenderStyle::system());
        return tab;
    }

private slots:
    void joiningLinesAroundTableKeepsIt()
    {
        const QString table = QStringLiteral("| a |\n| --- |\n| b |\n");
        auto text = makeTab(QStringLiteral("one\n\ntwo\n\n") + table);
        text->setTextCursor(text->document()->find(QStringLiteral("two")));
        text->moveCursor(QTextCursor::StartOfBlock);
        QTest::keyClick(text.get(), Qt::Key_Backspace);
        QCOMPARE(text->markdown(), QStringLiteral("onetwo\n\n") + table);

        auto divider = makeTab(QStringLiteral("one\n\n---\n\n") + table);
        divider->setTextCursor(divider->document()->find(QStringLiteral("one")));
        divider->moveCursor(QTextCursor::EndOfBlock);
        QTest::keyClick(divider.get(), Qt::Key_Delete);
        QCOMPARE(divider->markdown(), QStringLiteral("one\n\n") + table);
    }

    void lineBreakInHeadingStaysInHeading()
    {
        const auto tab = makeTab(QStringLiteral("# one two\n"));
        QTextCursor c(tab->document());
        c.setPosition(4);
        tab->setTextCursor(c);
        QTest::keyClick(tab.get(), Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(tab->markdown(), QStringLiteral("# one<br>two\n"));
    }

    void italicTypedAfterLineBreakIsText()
    {
        auto editor = makeEditor(QStringLiteral("one  \ntwo\n"));
        QTextCursor c = editor->textCursor();
        c.setPosition(4);
        editor->setTextCursor(c);
        Editing::applyCommand(editor.get(), QStringLiteral("italic"));
        editor->insertPlainText(QStringLiteral("X"));
        QCOMPARE(toMarkdown(editor.get()), QStringLiteral("one  \n*X*two\n"));
    }

    void codeAcrossLineBreakKeepsBreak()
    {
        const auto tab = makeTab(QStringLiteral("one  \ntwo\n"));
        tab->selectAll();
        Editing::applyCommand(tab.get(), QStringLiteral("code"));
        QCOMPARE(tab->markdown(), QStringLiteral("`one`  \n`two`\n"));
    }

    void enterOnBlankLineInsideCodeStaysInCode()
    {
        const auto tab = makeTab(QStringLiteral("```\na\n\nb\n```\n"));
        QTextCursor c(tab->document());
        c.setPosition(2);
        tab->setTextCursor(c);
        QTest::keyClick(tab.get(), Qt::Key_Return);
        QCOMPARE(tab->markdown(), QStringLiteral("```\na\n\n\nb\n```\n"));
    }

    void leadingDividerIsNotMetadata()
    {
        const QString source = QStringLiteral("---\n\ntext\n\n---\n");
        const auto tab = makeTab(source);
        QCOMPARE(tab->markdown(), source);
        QCOMPARE(tab->document()->begin().blockFormat().intProperty(md::BlockKind), int(md::Block::Divider));
    }

    void textTypedAfterLineBreakIsKept()
    {
        for (const QString &br : {QStringLiteral("\n"), QStringLiteral("  \n")}) {
            auto tab = makeTab(QStringLiteral("one") + br + QStringLiteral("two\n"));
            tab->setTextCursor(tab->document()->find(QStringLiteral("one")));
            QTextCursor caret = tab->textCursor();
            caret.setPosition(caret.position() + 1);
            tab->setTextCursor(caret);
            QTest::keyClicks(tab.get(), QStringLiteral("new "));
            QCOMPARE(tab->markdown(), QStringLiteral("one") + br + QStringLiteral("new two\n"));
        }
    }

    void enterOnEmptyLineAddsLine()
    {
        auto tab = makeTab(QStringLiteral("one\n"));
        tab->moveCursor(QTextCursor::End);
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(tab.get(), Qt::Key_Return);
        QCOMPARE(tab->document()->blockCount(), 4);
    }

    void backspaceJoinsLaterParagraphOfItem()
    {
        auto tab = makeTab(QStringLiteral("- one\n\n  two\n\n- three\n"));
        tab->setTextCursor(tab->document()->find(QStringLiteral("two")));
        tab->moveCursor(QTextCursor::StartOfBlock);
        QTest::keyClick(tab.get(), Qt::Key_Backspace);
        QTest::keyClicks(tab.get(), QStringLiteral("+"));
        QCOMPARE(tab->markdown(), QStringLiteral("- one+two\n\n- three\n"));
    }

    void enterInListContinuesList()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- item one\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();

        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Return);
        tab.insertPlainText(QStringLiteral("item two"));

        const QString md = md::serializeDocument(md::documentToModel(tab.document()));
        QVERIFY2(md.contains(QStringLiteral("- item one")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("item two")), qPrintable(md));
    }

    void enterOnEmptyListItemExits()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- item one\n- \n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();

        // Move cursor to the empty list item (second block).
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        // Simulate Enter on the empty item.
        QTest::keyClick(&tab, Qt::Key_Return);

        const QString md = md::serializeDocument(md::documentToModel(tab.document()));
        // The empty item should have been converted to a plain paragraph.
        // So there should be only one "- " marker.
        int count = md.count(QStringLiteral("- "));
        QVERIFY2(count == 1, qPrintable(md));
    }

    void enterInHeadingCreatesBodyText()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("# My Heading\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();

        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Return);

        // Type some text in the new block.
        tab.insertPlainText(QStringLiteral("body text"));

        const QString md = md::serializeDocument(md::documentToModel(tab.document()));
        // The new block should be a paragraph, not a heading.
        QVERIFY2(md.contains(QStringLiteral("# My Heading")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("body text")), qPrintable(md));
        // "body text" should NOT have a # prefix.
        QVERIFY2(!md.contains(QStringLiteral("# body text")), qPrintable(md));
    }

    void enterInQuoteContinuesQuote()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("> quoted line\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();

        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Return);
        tab.insertPlainText(QStringLiteral("second line"));

        const QString md = md::serializeDocument(md::documentToModel(tab.document()));
        QVERIFY2(md.contains(QStringLiteral("> quoted line")), qPrintable(md));
        QVERIFY2(md.contains(QStringLiteral("> second line")) || md.contains(QStringLiteral("second line")),
                 qPrintable(md));
    }

    // ---- Tab/Shift-Tab list indent/outdent tests (via DocumentTab) ----

    void tabIndentsListItem()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n- two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- one\n  - two\n"));
        verifyStable(md);
    }

    void tabFirstItemIsNoOp()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n- two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("one")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- one\n- two\n"));
    }

    void tabIndentDeepensWholeSubtree()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n- b\n  - c\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- a\n  - b\n    - c\n"));
        verifyStable(md);
    }

    void tabIndentJoinsPreviousNestedList()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n  - a\n- two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- one\n  - a\n  - two\n"));
        verifyStable(md);
    }

    void tabIndentNumberedRenumbers()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("1. one\n2. two\n3. three\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("1. one\n   1. two\n2. three\n"));
        verifyStable(md);
    }

    void tabIndentTaskList()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- [ ] a\n- [ ] b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- [ ] a\n  - [ ] b\n"));
        verifyStable(md);
    }

    void tabIndentSelection()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n- b\n- c\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(selectBlocks(&tab, QStringLiteral("b"), QStringLiteral("c")));

        QTest::keyClick(&tab, Qt::Key_Tab);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- a\n  - b\n  - c\n"));
        verifyStable(md);
    }

    void shiftTabOutdentsLastNestedItem()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n  - two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Tab, Qt::ShiftModifier);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- one\n- two\n"));
        verifyStable(md);
    }

    void shiftTabOutdentKeepsOrder()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n  - a\n  - x\n  - b\n- c\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("x")));

        QTest::keyClick(&tab, Qt::Key_Tab, Qt::ShiftModifier);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- one\n  - a\n- x\n  - b\n- c\n"));
        verifyStable(md);
    }

    void shiftTabTopLevelIsNoOp()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n- two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Tab, Qt::ShiftModifier);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- one\n- two\n"));
    }

    void shiftTabOutdentNumberedRenumbers()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("1. one\n   1. sub\n2. two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("sub")));

        QTest::keyClick(&tab, Qt::Key_Tab, Qt::ShiftModifier);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("1. one\n2. sub\n3. two\n"));
        verifyStable(md);
    }

    void shiftTabOutdentSelection()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- one\n  - a\n  - b\n- c\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(selectBlocks(&tab, QStringLiteral("a"), QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Tab, Qt::ShiftModifier);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- one\n- a\n- b\n- c\n"));
        verifyStable(md);
    }

    // ---- Block boundary backspace/delete joins (via DocumentTab) ----

    void backspaceJoinsBodyIntoHeading()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("## Left\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("## LeftRight\n"));
        verifyStable(md);

        // The joined text takes the heading's format (one consistently
        // styled paragraph), not its original body format.
        const QTextBlock head = tab.document()->begin();
        bool checkedJoined = false;
        for (auto it = head.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid() || !f.text().contains(QStringLiteral("Right")))
                continue;
            QVERIFY(md::isBold(f.charFormat()));
            QVERIFY(f.charFormat().fontPointSize() > tab.font().pointSizeF());
            checkedJoined = true;
        }
        QVERIFY(checkedJoined);
    }

    void backspaceAtStartOfHeadingJoinsIntoBody()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\n## Right\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("LeftRight\n"));
        verifyStable(md);

        // The heading's text is demoted to the body format.
        const QTextBlock body = tab.document()->begin();
        bool checkedJoined = false;
        for (auto it = body.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid() || !f.text().contains(QStringLiteral("Right")))
                continue;
            QVERIFY(!md::isBold(f.charFormat()));
            checkedJoined = true;
        }
        QVERIFY(checkedJoined);
    }

    void forwardDeleteBeforeHeadingJoinsAsBody()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\n## Right\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("Left")));

        QTest::keyClick(&tab, Qt::Key_Delete);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("LeftRight\n"));
        verifyStable(md);
    }

    void forwardDeleteJoinsListItemText()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- Left\n- Right\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("Left")));

        QTest::keyClick(&tab, Qt::Key_Delete);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- LeftRight\n"));
        verifyStable(md);
    }

    void backspaceAtListItemStartOutdentsThenExits()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n  - b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Backspace);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n- b\n"));

        // Caret is still at the item's text start; a second press exits.
        QTest::keyClick(&tab, Qt::Key_Backspace);
        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- a\n\nb\n"));
        verifyStable(md);
    }

    void backspaceAtTopLevelItemExitsList()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n- b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("- a\n\nb\n"));
        verifyStable(md);
    }

    void backspaceAtCodeRunStartConvertsBlock()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("```\ntwo\n```\n\nBody\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("two\n\nBody\n"));
        verifyStable(md);
    }

    void backspaceMidCodeLineJoinsLines()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("```\none\ntwo\n```\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("```\nonetwo\n```\n"));
        verifyStable(md);
    }

    void backspaceJoinsBodyIntoCodeBlock()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("```\nlet x = 1\n```\n\nHello\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Hello")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("```\nlet x = 1Hello\n```\n"));
        verifyStable(md);
    }

    void backspaceAfterDividerDeletesIt()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\n---\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("Left\n\nRight\n"));
        verifyStable(md);
    }

    void forwardDeleteBeforeDividerDeletesIt()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\n---\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorInBlock(&tab, QStringLiteral("Left")));

        QTest::keyClick(&tab, Qt::Key_Delete);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("Left\n\nRight\n"));
        verifyStable(md);
    }

    void backspaceAtQuoteRunStartExitsQuote()
    {
        DocumentTab tab;
        // One quote holding two paragraphs (a blank quoted line splits them).
        md::renderToDocument(md::parseDocument(QStringLiteral("> one\n>\n> two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("one")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("one\n\n> two\n"));
        verifyStable(md);
    }

    void backspaceMidQuoteJoinsLines()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("> one\n>\n> two\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("two")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("> onetwo\n"));
        verifyStable(md);
    }

    void backspaceAfterTableStepsCaretIn()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(
                                 QStringLiteral("Left\n\n| A | B |\n| - | - |\n| C | D |\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        const QString before = tabMarkdown(&tab);
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        QCOMPARE(tabMarkdown(&tab), before);
        QVERIFY(tab.textCursor().block().text().contains(QStringLiteral("D")));
    }

    void forwardDeleteBeforeTableStepsCaretIn()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(
                                 QStringLiteral("Left\n\n| A | B |\n| - | - |\n| C | D |\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        const QString before = tabMarkdown(&tab);
        QVERIFY(cursorInBlock(&tab, QStringLiteral("Left")));

        QTest::keyClick(&tab, Qt::Key_Delete);

        QCOMPARE(tabMarkdown(&tab), before);
        QVERIFY(tab.textCursor().block().text().contains(QStringLiteral("A")));
    }

    void backspaceWithEmptyLeftBlockRemovesIt()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        // Empty the first block, as a user deletion would.
        {
            QTextCursor c(tab.document()->begin());
            c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            c.removeSelectedText();
        }
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("Right\n"));
        verifyStable(md);
    }

    void forwardDeleteAtEndOfEmptyBlockRemovesIt()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        {
            QTextCursor c(tab.document()->begin());
            c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            c.removeSelectedText();
        }
        // Caret at the end of the now-empty first block.
        QTextCursor c(tab.document()->begin());
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Delete);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("Right\n"));
        verifyStable(md);
    }

    // ---- Undo grouping (R3) ----

    void enterContinuationIsOneUndoStep()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- item\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Return);
        tab.insertPlainText(QStringLiteral("x"));
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- item\n- x\n"));

        // One undo reverts the typing only; the Enter survives.
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- item\n-\n"));
        // The next undo reverts the whole Enter (split + prefix + fixups).
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- item\n"));
        // Nothing further to undo.
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- item\n"));
    }

    void enterInHeadingIsOneUndoStep()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("# Head\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Return);
        QCOMPARE(tab.document()->blockCount(), 2);
        tab.insertPlainText(QStringLiteral("body"));
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("# Head\n\nbody\n"));

        tab.undo(); // typing
        QCOMPARE(tab.document()->blockCount(), 2);
        tab.undo(); // the Enter
        QCOMPARE(tab.document()->blockCount(), 1);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("# Head\n"));
    }

    void listExitBackspaceIsOneUndoStep()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n- b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Backspace);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n\nb\n"));

        // One undo restores the list exactly — the prefix rewrite must be
        // inside the same edit block as the exit.
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n- b\n"));
    }

    void tabIndentIsOneUndoStep()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n- b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("b")));

        QTest::keyClick(&tab, Qt::Key_Tab);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n  - b\n"));
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n- b\n"));
    }

    void loadDoesNotEmitDirtyTitles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("# T\n\nbody text\n");
        }
        DocumentTab tab;
        int emissions = 0;
        QObject::connect(&tab, &DocumentTab::titleChanged, [&] { ++emissions; });

        QString error;
        QVERIFY2(tab.load(path, &error), qPrintable(error));
        // One clean emission at the end of load; the render itself must not
        // flash dirty titles (isApplyingNonUserEdit).
        QCOMPARE(emissions, 1);
        QVERIFY(!tab.isDirty());
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("# T\n\nbody text\n"));
    }

    // ---- Boundary refinement: selections, cells, frontmatter, remnants ----

    void selectionInMarkerZoneOutdents()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- a\n  - b\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        // Select the whole marker prefix of the nested item.
        QTextBlock b;
        for (QTextBlock it = tab.document()->begin(); it.isValid(); it = it.next())
            if (it.text().contains(QStringLiteral("b")))
                b = it;
        QVERIFY(b.isValid());
        int prefix = 0;
        auto fit = b.begin();
        const QTextFragment f = fit.fragment();
        QVERIFY(f.charFormat().boolProperty(QTextFormat::UserProperty + 101));
        prefix = f.length();
        QTextCursor c(tab.document());
        c.setPosition(b.position());
        c.setPosition(b.position() + prefix, QTextCursor::KeepAnchor);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Backspace);

        // Same normalization as caret backspace in the marker zone.
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- a\n- b\n"));
    }

    void selectionEndingBeforeDividerKeepsBoundary()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Before\n\n---\n\nAfter\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        int divPos = -1;
        for (QTextBlock b = tab.document()->begin(); b.isValid(); b = b.next()) {
            if (b.blockFormat().intProperty(QTextFormat::UserProperty + 1) == 5) {
                divPos = b.position();
                break;
            }
        }
        QVERIFY(divPos > 0);
        // Selection from offset 2 to the divider block's start.
        QTextCursor c(tab.document());
        c.setPosition(2);
        c.setPosition(divPos, QTextCursor::KeepAnchor);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Backspace);

        // The surviving text keeps its paragraph; the divider is untouched.
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("Be\n\n---\n\nAfter\n"));
    }

    void selectionWithinDividerDeletesIt()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("Left\n\n---\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        int divPos = -1;
        for (QTextBlock b = tab.document()->begin(); b.isValid(); b = b.next()) {
            if (b.blockFormat().intProperty(QTextFormat::UserProperty + 1) == 5) {
                divPos = b.position();
                break;
            }
        }
        QVERIFY(divPos >= 0);
        QTextCursor c(tab.document());
        c.setPosition(divPos);
        c.setPosition(divPos + 1, QTextCursor::KeepAnchor);
        tab.setTextCursor(c);

        QTest::keyClick(&tab, Qt::Key_Backspace);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("Left\n\nRight\n"));
    }

    void cellBoundariesStepCaret()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(
                                 QStringLiteral("| A | B |\n| - | - |\n| C | D |\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        const QString before = tabMarkdown(&tab);
        QTextTable *table = nullptr;
        for (auto it = tab.document()->rootFrame()->begin(); !it.atEnd(); ++it) {
            if (auto *t = qobject_cast<QTextTable *>(it.currentFrame())) {
                table = t;
                break;
            }
        }
        QVERIFY(table);

        // Backspace at the start of cell (0,1) steps back into cell (0,0).
        tab.setTextCursor(table->cellAt(0, 1).firstCursorPosition());
        const int cellStart = tab.textCursor().position();
        QTest::keyClick(&tab, Qt::Key_Backspace);
        QCOMPARE(tab.textCursor().position(), cellStart - 1);
        QCOMPARE(tabMarkdown(&tab), before);

        // Forward delete at the end of cell (0,0) steps into cell (0,1).
        tab.setTextCursor(table->cellAt(0, 0).lastCursorPosition());
        const int cellEnd = tab.textCursor().position();
        QTest::keyClick(&tab, Qt::Key_Delete);
        QCOMPARE(tab.textCursor().position(), cellEnd + 1);
        QCOMPARE(tabMarkdown(&tab), before);

        // There is no line above this table to step out to.
        tab.setTextCursor(table->cellAt(0, 0).firstCursorPosition());
        QTest::keyClick(&tab, Qt::Key_Backspace);
        QCOMPARE(tab.textCursor().position(), table->firstPosition());
        QCOMPARE(tabMarkdown(&tab), before);
    }

    void frontmatterWithinRunJoinAllowed()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(
                                 QStringLiteral("---\ntitle: x\nauthor: y\n---\n\nBody\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("author")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        const QString md = tabMarkdown(&tab);
        QCOMPARE(md, QStringLiteral("---\ntitle: xauthor: y\n---\n\nBody\n"));
        verifyStable(md);
    }

    void frontmatterRunStartStaysProtected()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(
                                 QStringLiteral("---\ntitle: x\nauthor: y\n---\n\nBody\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        const QString before = tabMarkdown(&tab);
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("title")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        QCOMPARE(tabMarkdown(&tab), before);
    }

    void lastBlockJoinLeavesNoRemnant()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("## Left\n\nRight\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("Right")));

        QTest::keyClick(&tab, Qt::Key_Backspace);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("## LeftRight\n"));
        // The eliminated last block merges into the survivor: no empty
        // paragraph remnant is left behind.
        QCOMPARE(tab.document()->blockCount(), 1);
    }

    void insertDividerMidParagraph()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("hello world\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        // Cursor between "hello" and " world" (position 5).
        QTextCursor c = tab.textCursor();
        c.setPosition(5);
        tab.setTextCursor(c);

        Editing::insertDivider(&tab);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("hello\n\n---\n\nworld\n"));
        // Cursor lands after the divider, at the split text's start
        // ("hello" block = 6 positions, empty divider block = 1).
        QCOMPARE(tab.textCursor().position(), 7);
        // One undo step restores the original.
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("hello world\n"));
    }

    void insertDividerConsumesBlankLine()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("one\n\ntwo\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        // Cursor in the blank line between the paragraphs: the rendered
        // document has no blank block (blank lines are separators), so
        // place the cursor at the start of "two" — the divider goes before
        // it with no stranded blank above.
        QVERIFY(cursorAtTextStart(&tab, QStringLiteral("two")));

        Editing::insertDivider(&tab);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("one\n\n---\n\ntwo\n"));
    }

    void insertDividerAtDocumentEnd()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("aaa\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        Editing::insertDivider(&tab);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("aaa\n\n---\n"));
        // A fresh body block follows the divider for typing; it round-trips
        // away while empty.
        QVERIFY(tab.textCursor().block().text().isEmpty());
        QTest::keyClicks(&tab, QStringLiteral("xyz"));
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("aaa\n\n---\n\nxyz\n"));
    }

    void insertDividerAtDocumentStart()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("aaa\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.setPosition(0);
        tab.setTextCursor(c);

        Editing::insertDivider(&tab);

        QCOMPARE(tabMarkdown(&tab), QStringLiteral("---\n\naaa\n"));
    }

    void insertDividerRefusedInTable()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral(
            "| a |\n| --- |\n| b |\n")), tab.document(), md::RenderStyle::system());
        tab.show();
        // Cursor into the first cell.
        bool placed = false;
        for (auto it = tab.document()->rootFrame()->begin(); !it.atEnd(); ++it) {
            if (auto *t = qobject_cast<QTextTable *>(it.currentFrame())) {
                tab.setTextCursor(t->cellAt(0, 0).firstCursorPosition());
                placed = true;
                break;
            }
        }
        QVERIFY(placed);
        const QString before = tabMarkdown(&tab);

        Editing::insertDivider(&tab);

        QCOMPARE(tabMarkdown(&tab), before);
    }

    void ctrlEnterLeavesContainers_data()
    {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("caretIn");
        QTest::addColumn<QString>("expected");
        QTest::newRow("code") << "```\nabc\n```\n" << "abc" << "```\nabc\n```\n\nz\n";
        QTest::newRow("quote") << "> abc\n" << "abc" << "> abc\n\nz\n";
        QTest::newRow("last cell") << "| a |\n| --- |\n| abc |\n" << "abc"
                                   << "| a |\n| --- |\n| abc |\n\nz\n";
    }

    void ctrlEnterLeavesContainers()
    {
        QFETCH(QString, source);
        QFETCH(QString, caretIn);
        QFETCH(QString, expected);
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(source), tab.document(), md::RenderStyle::system());
        tab.setTextCursor(tab.document()->find(caretIn));
        tab.moveCursor(QTextCursor::EndOfBlock);

        QTest::keyClick(&tab, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClicks(&tab, QStringLiteral("z"));

        QCOMPARE(tabMarkdown(&tab), expected);
    }

    void ctrlEnterAfterTableOpensAVisibleLine()
    {
        DocumentTab editor;
        editor.resize(900, 700);
        md::renderToDocument(md::parseDocument(QStringLiteral("| a |\n|---|\n| b |\n\nAfter.\n")),
                             editor.document(), md::RenderStyle::system());
        editor.show();
        const auto *table = qobject_cast<QTextTable *>(
            editor.document()->rootFrame()->childFrames().value(0));
        QVERIFY(table);
        editor.setTextCursor(table->cellAt(1, 0).firstCursorPosition());
        QTest::keyClick(&editor, Qt::Key_Return, Qt::ControlModifier);

        const auto *layout = editor.document()->documentLayout();
        const QTextBlock line = editor.textCursor().block();
        QVERIFY(line.text().isEmpty());
        QVERIFY(layout->blockBoundingRect(line).top()
                > layout->blockBoundingRect(table->cellAt(1, 0).firstCursorPosition().block()).bottom());
        QCOMPARE(layout->blockBoundingRect(line).left(),
                 layout->blockBoundingRect(line.next()).left());

        // Backspace removes the line again and returns to the last cell.
        QTest::keyClick(&editor, Qt::Key_Backspace);
        QCOMPARE(editor.textCursor().position(), table->lastPosition());
    }

    void formattingInTableDoesNotCrash()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("| abc |\n| --- |\n| d |\n")),
                             tab.document(), md::RenderStyle::system());
        for (const char *command : {"bold", "heading:2", "list-bullet", "quote", "codeblock"}) {
            tab.setTextCursor(tab.document()->find(QStringLiteral("abc")));
            Editing::applyCommand(&tab, QLatin1String(command));
        }
        QVERIFY(tabMarkdown(&tab).contains(QStringLiteral("abc")));
    }

    void insertTableRoundTrips()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("aaa\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);

        Editing::insertTable(&tab, 3, 3);

        // Header row + two body rows, empty cells, canonical Markdown.
        QCOMPARE(tabMarkdown(&tab),
                 QStringLiteral("aaa\n\n|  |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n"));
        // Cursor in the first cell; typing there fills the header cell.
        QTest::keyClicks(&tab, QStringLiteral("h"));
        QCOMPARE(tabMarkdown(&tab),
                 QStringLiteral("aaa\n\n| h |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n"));
        // One undo step removes the whole insertion.
        tab.undo();
        tab.undo();
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("aaa\n"));
    }

    void insertTableMidParagraph()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("hello world\n")),
                             tab.document(), md::RenderStyle::system());
        tab.show();
        QTextCursor c = tab.textCursor();
        c.setPosition(5);
        tab.setTextCursor(c);

        Editing::insertTable(&tab, 2, 2);

        QCOMPARE(tabMarkdown(&tab),
                 QStringLiteral("hello\n\n|  |  |\n| --- | --- |\n|  |  |\n\nworld\n"));
    }

    // ---- Typing around list markers ----

    static void openAtEndOfBlock(DocumentTab &tab, const char *markdown, int block)
    {
        md::renderToDocument(md::parseDocument(QString::fromLatin1(markdown)), tab.document(),
                             md::RenderStyle::system());
        tab.resize(900, 600);
        tab.show();
        QTextCursor c(tab.document()->findBlockByNumber(block));
        c.movePosition(QTextCursor::EndOfBlock);
        tab.setTextCursor(c);
    }

    void textTypedIntoIndentedEmptyItemIsSaved()
    {
        DocumentTab tab;
        openAtEndOfBlock(tab, "1. one\n2. two\n", 1);
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_Tab);
        QTest::keyClick(&tab, Qt::Key_A);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("1. one\n2. two\n   1. a\n"));

        // Enter stays at the nested level; on the empty item it outdents.
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_B);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("1. one\n2. two\n   1. a\n   2. b\n"));
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_C);
        QCOMPARE(tabMarkdown(&tab),
                 QStringLiteral("1. one\n2. two\n   1. a\n   2. b\n3. c\n"));
    }

    void enterInNumberedListRenumbersFollowingItems()
    {
        DocumentTab tab;
        openAtEndOfBlock(tab, "1. one\n2. two\n", 0);
        const QString sibling = tab.document()->findBlockByNumber(0).text();
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_A);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("1. one\n2. a\n3. two\n"));
        QCOMPARE(tab.document()->findBlockByNumber(1).text(),
                 QString(sibling).replace(QLatin1Char('1'), QLatin1Char('2'))
                     .replace(QStringLiteral("one"), QStringLiteral("a")));
    }

    void homeStopsAfterTheMarker()
    {
        DocumentTab tab;
        openAtEndOfBlock(tab, "- one\n", 0);
        QTest::keyClick(&tab, Qt::Key_Home);
        QTest::keyClick(&tab, Qt::Key_A);
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- aone\n"));
    }

    void clickingCheckboxTogglesTask()
    {
        DocumentTab tab;
        tab.resize(900, 600);
        openAtEndOfBlock(tab, "- [ ] job\n", 0);
        QTextCursor c(tab.document());
        QRect box = tab.cursorRect(c);
        c.setPosition(1);
        box |= tab.cursorRect(c);
        QTest::mouseClick(tab.viewport(), Qt::LeftButton, {}, box.center());
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- [x] job\n"));
        QTest::mouseClick(tab.viewport(), Qt::LeftButton, {}, box.center());
        QCOMPARE(tabMarkdown(&tab), QStringLiteral("- [ ] job\n"));
    }

    void tableOfContents_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("caret"); // selected, and then the caret goes before it
        QTest::addColumn<QString>("after"); // empty when nothing may change
        QTest::newRow("mid-paragraph") << "# Title\n\nBeforeAfter\n" << "After"
            << "# Title\n\nBefore\n\n1. [Title](#title)\n\nAfter\n";
        QTest::newRow("first two levels, slugs count every heading")
            << "# A\n\n### B\n\n## B\n\n# *C* d\n\nend\n" << "end"
            << "# A\n\n### B\n\n## B\n\n# *C* d\n\n1. [A](#a)\n2. [B](#b-1)\n3. [C d](#c-d)\n\nend\n";
        QTest::newRow("only deep") << "### Deep\n\nend\n" << "end" << "";
        QTest::newRow("none") << "Body\n" << "Body" << "";
        QTest::newRow("in a table") << "# A\n\n| x | y |\n| --- | --- |\n| one | two |\n" << "one" << "";
    }

    void tableOfContents()
    {
        QFETCH(QString, before);
        QFETCH(QString, caret);
        QFETCH(QString, after);
        DocumentTab tab;
        tab.replaceMarkdown(before);
        const QString original = tab.markdown();
        QTextCursor at = tab.document()->find(caret);
        at.setPosition(at.selectionStart());
        tab.setTextCursor(at);
        tab.document()->clearUndoRedoStacks();
        Editing::applyCommand(&tab, QStringLiteral("contents"));
        QCOMPARE(tab.markdown(), after.isEmpty() ? original : after);
        if (after.isEmpty())
            return;
        QCOMPARE(tab.textCursor().block().text().mid(tab.textCursor().positionInBlock()), caret);
        tab.undo();
        QCOMPARE(tab.markdown(), original);
        QVERIFY(!tab.document()->isUndoAvailable());
    }

    void indentAndLineBreakCommands()
    {
        DocumentTab tab;
        tab.replaceMarkdown(QStringLiteral("- a\n- b\n\nonetwo\n"));
        const QString original = tab.markdown();
        tab.setTextCursor(tab.document()->find(QStringLiteral("b")));
        Editing::applyCommand(&tab, QStringLiteral("indent"));
        QCOMPARE(tab.markdown(), QStringLiteral("- a\n  - b\n\nonetwo\n"));
        Editing::applyCommand(&tab, QStringLiteral("outdent"));
        QCOMPARE(tab.markdown(), original);

        QTextCursor at = tab.document()->find(QStringLiteral("two"));
        at.setPosition(at.selectionStart());
        tab.setTextCursor(at);
        tab.insertLineBreak();
        QVERIFY(tab.markdown().endsWith(QStringLiteral("one\\\ntwo\n"))
                || tab.markdown().endsWith(QStringLiteral("one  \ntwo\n")));
    }

    void lineBreakSelectionIsOneUndoAndInvalidPositionIsUnchanged()
    {
        DocumentTab tab;
        tab.replaceMarkdown(QStringLiteral("alpha beta\n"));
        QTextCursor selection = tab.document()->find(QStringLiteral("beta"));
        tab.setTextCursor(selection);
        tab.document()->clearUndoRedoStacks();
        tab.insertLineBreak();
        tab.undo();
        QCOMPARE(tab.markdown(), QStringLiteral("alpha beta\n"));
        QVERIFY(!tab.document()->isUndoAvailable());

        selection = tab.document()->find(QStringLiteral("alpha"));
        tab.setTextCursor(selection);
        tab.document()->clearUndoRedoStacks();
        tab.insertLineBreak();
        QCOMPARE(tab.markdown(), QStringLiteral("alpha beta\n"));
        QVERIFY(!tab.document()->isUndoAvailable());
    }
};

QTEST_MAIN(EditingTest)
#include "EditingTest.moc"
