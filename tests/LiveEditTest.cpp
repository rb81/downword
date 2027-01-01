#include "DocumentTab.h"
#include "Editing.h"
#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"

#include <QFile>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

// Edits the assistant writes into an open document: exact content, one undo
// step per turn, a clean rollback, and no way in for the user meanwhile.
class LiveEditTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    std::unique_ptr<DocumentTab> open(const QString &markdown)
    {
        QFile file(m_dir.filePath(QStringLiteral("doc.md")));
        if (!file.open(QIODevice::WriteOnly))
            qFatal("cannot write test file");
        file.write(markdown.toUtf8());
        file.close();
        auto tab = std::make_unique<DocumentTab>();
        tab->resize(800, 600);
        tab->show();
        QString error;
        if (!tab->load(file.fileName(), &error))
            qFatal("%s", qPrintable(error));
        return tab;
    }

    static QString text(const DocumentTab &tab)
    {
        return tab.isSourceMode() ? tab.toPlainText()
                                  : md::serializeDocument(md::documentToModel(tab.document()));
    }

    // Heights and positions, against the same content rendered from scratch.
    static QStringList layoutOf(QTextDocument *doc)
    {
        QStringList out;
        for (const auto &node : md::DocumentLayout::of(doc)->nodes())
            if (!node.hidden)
                out << QStringLiteral("%1 %2 %3 %4 %5").arg(node.kind).arg(node.rect.x()).arg(node.rect.y())
                           .arg(node.rect.width()).arg(node.rect.height());
        return out;
    }

private slots:
    void init()
    {
        // A whole replacement would hide a splice that went wrong.
        QTest::failOnWarning(QRegularExpression(QStringLiteral("replaced whole")));
    }

    void replacesContentExactly_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        const QString table = QStringLiteral("| a | b |\n| --- | --- |\n| 1 | 2 |\n");
        const QStringList parts = {
            QString(),
            QStringLiteral("Plain one.\n"),
            QStringLiteral("# Heading\n\nPlain **bold** text.\n"),
            QStringLiteral("Intro\n\n- one\n- two\n  - nested\n\nOutro\n"),
            QStringLiteral("Intro\n\n- one\n- 2\n\nOutro\n"),
            QStringLiteral("- [ ] task\n- [x] done\n"),
            QStringLiteral("Intro\n\n> quoted\n>\n> more\n\nOutro\n"),
            QStringLiteral("Intro\n\n") + table + QStringLiteral("\nOutro\n"),
            table,
            table + QStringLiteral("\nOutro\n"),
            QStringLiteral("Intro\n\n") + table,
            QStringLiteral("Intro\n\n```c\nint a;\nint b;\n```\n\nOutro\n"),
            QStringLiteral("Intro\n\n---\n\nOutro\n"),
            QStringLiteral("Intro\n\nOutro\n"),
            QStringLiteral("Same\n\nSame\n\nSame\n"),
            QStringLiteral("Same\n\nSame\n"),
        };
        for (int i = 0; i < parts.size(); ++i)
            for (int j = 0; j < parts.size(); ++j)
                QTest::addRow("%d to %d", i, j) << parts[i] << parts[j];
    }

    void replacesContentExactly()
    {
        QFETCH(QString, before);
        QFETCH(QString, after);
        auto tab = open(before);
        const QString original = text(*tab);
        tab->beginLiveEdit();
        tab->applyLiveStep(after);
        const QString expected = tab->canonicalMarkdown(after);
        QCOMPARE(text(*tab), expected);

        auto fresh = open(after);
        QCOMPARE(layoutOf(tab->document()), layoutOf(fresh->document()));

        tab->finishLiveEdit();
        if (original == expected) {
            QVERIFY(!tab->document()->isUndoAvailable());
            return;
        }
        tab->undo();
        QCOMPARE(text(*tab), original);
        QVERIFY(!tab->document()->isUndoAvailable());
        tab->redo();
        QCOMPARE(text(*tab), expected);
    }

    void onlyTheChangedPartIsRewritten()
    {
        auto tab = open(QStringLiteral("One\n\n- a\n- b\n\nTwo\n\n| a |\n| --- |\n| b |\n\nThree\n\nFour\n"));
        int lowest = INT_MAX, highest = 0;
        connect(tab->document(), &QTextDocument::contentsChange, this, [&](int position, int, int added) {
            lowest = qMin(lowest, position);
            highest = qMax(highest, position + added);
        });
        tab->beginLiveEdit();
        tab->applyLiveStep(QStringLiteral("One\n\n- a\n- b\n\nTwo\n\n| a |\n| --- |\n| c |\n\nThree\n\nFour\n"));
        QVERIFY(lowest >= tab->document()->find(QStringLiteral("Two")).selectionStart());
        QVERIFY(highest <= tab->document()->find(QStringLiteral("Four")).selectionStart());
    }

    void aTurnUndoesAsOneStep_data()
    {
        QTest::addColumn<bool>("source");
        QTest::newRow("rendered") << false;
        QTest::newRow("source") << true;
    }

    void aTurnUndoesAsOneStep()
    {
        QFETCH(bool, source);
        auto tab = open(QStringLiteral("One\n\nTwo\n\nThree\n"));
        if (source)
            tab->toggleSourceMode();
        const QString original = text(*tab);
        QTextCursor typing(tab->document());
        typing.insertText(QStringLiteral("My "));
        const QString typed = text(*tab);

        tab->beginLiveEdit();
        tab->applyLiveStep(typed); // changes nothing, so adds no step
        tab->applyLiveStep(QStringLiteral("My One\n\n- a\n- b\n\nThree\n"));
        tab->applyLiveStep(QStringLiteral("My One\n\n- a\n- b\n\nThree more\n"));
        tab->finishLiveEdit();
        QCOMPARE(text(*tab), QStringLiteral("My One\n\n- a\n- b\n\nThree more\n"));

        tab->undo();
        QCOMPARE(text(*tab), typed);
        tab->undo();
        QCOMPARE(text(*tab), original);
    }

    void manyRandomStepsStayExact()
    {
        const QStringList parts = {
            QStringLiteral("Same"), QStringLiteral("Other *text*"), QStringLiteral("## Heading"),
            QStringLiteral("- a\n- b"), QStringLiteral("1. a\n\n   more\n2. b"), QStringLiteral("> q\n>\n> - x"),
            QStringLiteral("| a |\n| --- |\n| 1 |"), QStringLiteral("```\ncode\n\nmore\n```"),
            QStringLiteral("---"), QStringLiteral("- [ ] t"), QStringLiteral("<div>\nraw\n</div>"),
        };
        QRandomGenerator random(7);
        for (int run = 0; run < 60; ++run) {
            QStringList blocks;
            for (int i = 0; i < 8; ++i)
                blocks.append(parts[random.bounded(parts.size())]);
            auto tab = open(blocks.join(QStringLiteral("\n\n")) + QLatin1Char('\n'));
            const QString original = text(*tab);
            tab->beginLiveEdit();
            for (int step = 0; step < 6; ++step) {
                const int at = random.bounded(blocks.size());
                if (random.bounded(3) == 0 && blocks.size() > 2)
                    blocks.removeAt(at);
                else if (random.bounded(2))
                    blocks.insert(at, parts[random.bounded(parts.size())]);
                else
                    blocks[at] = parts[random.bounded(parts.size())];
                const QString markdown = blocks.join(QStringLiteral("\n\n")) + QLatin1Char('\n');
                tab->applyLiveStep(markdown);
                QCOMPARE(text(*tab), tab->canonicalMarkdown(markdown));
            }
            tab->rollbackLiveEdit();
            QCOMPARE(text(*tab), original);
            QVERIFY(!tab->document()->isUndoAvailable());
        }
    }

    void rollbackLeavesNoTrace()
    {
        auto tab = open(QStringLiteral("One\n\nTwo\n"));
        const QString original = text(*tab);
        tab->beginLiveEdit();
        tab->applyLiveStep(QStringLiteral("One\n\n| a |\n| --- |\n| b |\n"));
        tab->applyLiveStep(QStringLiteral("Zero\n"));
        tab->rollbackLiveEdit();
        QCOMPARE(text(*tab), original);
        QVERIFY(!tab->document()->isUndoAvailable());
        QVERIFY(!tab->document()->isRedoAvailable());
        QVERIFY(!tab->isDirty());

        tab->beginLiveEdit();
        tab->rollbackLiveEdit(); // no steps made
        QCOMPARE(text(*tab), original);
    }

    void aLockedDocumentTakesNoEdits()
    {
        auto tab = open(QStringLiteral("One\n\n- [ ] two\n"));
        const QString original = text(*tab);
        QTest::keyClicks(tab.get(), QStringLiteral("x"));
        const QString typed = text(*tab);
        QVERIFY(typed != original);

        tab->setLocked(true);
        for (const int key : {Qt::Key_Y, Qt::Key_Return, Qt::Key_Backspace, Qt::Key_Delete, Qt::Key_Tab})
            QTest::keyClick(tab.get(), Qt::Key(key));
        QTest::keySequence(tab.get(), QKeySequence::Undo);
        QTest::keySequence(tab.get(), QKeySequence::Paste);
        tab->selectAll();
        QTest::keySequence(tab.get(), QKeySequence::Cut);
        Editing::handleCutKey(tab.get());
        Editing::handlePasteKey(tab.get());
        Editing::applyCommand(tab.get(), QStringLiteral("bold"));
        tab->undo();
        tab->toggleSourceMode();
        QVERIFY(!tab->isSourceMode());
        QCOMPARE(text(*tab), typed);

        tab->setLocked(false);
        tab->undo();
        QCOMPARE(text(*tab), original);
    }

    void changesShowUntilTheNextEdit()
    {
        auto tab = open(QStringLiteral("One\n\nTwo changed\n\nThree\n"));
        tab->showChangesSince(QStringLiteral("One\n\nTwo\n\nThree\n"));
        QVERIFY(tab->showsChanges());
        QCOMPARE(tab->extraSelections().size(), 1);
        QCOMPARE(tab->extraSelections().first().cursor.selectedText(), QStringLiteral("Two changed"));

        QSignalSpy spy(tab.get(), &DocumentTab::changesHighlightChanged);
        QTest::keyClicks(tab.get(), QStringLiteral("x"));
        QVERIFY(!tab->showsChanges());
        QVERIFY(tab->extraSelections().isEmpty());
        QCOMPARE(spy.size(), 1);
    }

    void replacingAHighlightedDocument_data()
    {
        QTest::addColumn<bool>("flash");
        QTest::newRow("persistent") << false;
        QTest::newRow("flash") << true;
    }

    void replacingAHighlightedDocument()
    {
        QFETCH(bool, flash);
        auto tab = open(QStringLiteral("One\n\nTwo\n"));
        if (flash)
            tab->replaceMarkdown(QStringLiteral("One\n\nTwo changed\n"));
        else
            tab->showChangesSince(QStringLiteral("One\n\nOld\n"));
        QCOMPARE(tab->showsChanges(), !flash);

        const QString path = m_dir.filePath(QStringLiteral("other.md"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("# Next\n\nNew content\n"), 20);
        file.close();
        QString error;
        QVERIFY2(tab->load(path, &error), qPrintable(error));
        QVERIFY(!tab->showsChanges());
        QVERIFY(tab->extraSelections().isEmpty());
        QCOMPARE(tab->markdown(), QStringLiteral("# Next\n\nNew content\n"));
        tab->showChangesSince(QStringLiteral("# Next\n\nOld content\n"));
        QCoreApplication::processEvents();
        QVERIFY(tab->showsChanges());
        QCOMPARE(tab->extraSelections().size(), 1);
    }

    void clearingAHighlightedDocument()
    {
        auto tab = open(QStringLiteral("One\n\nTwo changed\n"));
        tab->showChangesSince(QStringLiteral("One\n\nTwo\n"));
        QVERIFY(tab->showsChanges());
        tab->document()->clear();
        tab->insertPlainText(QStringLiteral("New text"));
        QCoreApplication::processEvents();
        QVERIFY(!tab->showsChanges());
        QCOMPARE(tab->toPlainText(), QStringLiteral("New text"));
    }

    void changesOfEveryKindAreMarked_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        QTest::addColumn<QStringList>("marked");
        QTest::newRow("bold") << "One\n\nTwo\n" << "One\n\n**Two**\n" << QStringList{"Two"};
        QTest::newRow("heading") << "One\n\nTwo\n" << "# One\n\nTwo\n" << QStringList{"One"};
        QTest::newRow("list") << "One\n\nTwo\n" << "One\n\n- Two\n" << QStringList{QStringLiteral("\u2022\tTwo")};
        QTest::newRow("link") << "[a](x)\n" << "[a](y)\n" << QStringList{"a"};
        QTest::newRow("removed") << "One\n\nTwo\n\nThree\n" << "One\n\nThree\n" << QStringList{"Three"};
        QTest::newRow("removed at the end") << "One\n\nTwo\n" << "One\n" << QStringList{"One"};
        QTest::newRow("several") << "a\n\nb\n\nc\n" << "A\n\nb\n\n*c*\n" << QStringList{"A", "c"};
    }

    void changesOfEveryKindAreMarked()
    {
        QFETCH(QString, before);
        QFETCH(QString, after);
        QFETCH(QStringList, marked);
        auto tab = open(after);
        tab->showChangesSince(before);
        QStringList found;
        for (const auto &selection : tab->extraSelections())
            found << selection.cursor.selectedText();
        QCOMPARE(found, marked);
    }

    void showingChangesScrollsToThem()
    {
        QString before;
        for (int i = 0; i < 80; ++i)
            before += QStringLiteral("Paragraph %1\n\n").arg(i);
        auto tab = open(QString(before).replace(QLatin1String("Paragraph 70"), QLatin1String("Rewritten")));
        tab->resize(800, 500);
        tab->show();
        QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
        tab->showChangesSince(before);
        QCOMPARE(tab->extraSelections().size(), 1);
        QTextCursor start = tab->extraSelections().first().cursor;
        start.setPosition(start.selectionStart());
        QVERIFY(tab->viewport()->rect().intersects(tab->cursorRect(start)));
    }

    void anotherFileIsAnotherDocument()
    {
        auto tab = open(QStringLiteral("One\n"));
        const QUuid id = tab->documentId();
        QString error;
        QVERIFY(tab->saveAs(m_dir.filePath(QStringLiteral("renamed.md")), &error));
        QCOMPARE(tab->documentId(), id);
        QVERIFY(tab->load(m_dir.filePath(QStringLiteral("doc.md")), &error));
        QVERIFY(tab->documentId() != id);
    }
};

QTEST_MAIN(LiveEditTest)
#include "LiveEditTest.moc"
