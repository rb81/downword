#include "DocumentTab.h"
#include "ScriptedClient.h"
#include "ai/Diff.h"
#include "ai/ModelCatalog.h"
#include "ai/SecretStore.h"
#include "ai/Workspace.h"
#include "storage/Storage.h"
#include "studio/AssistantPane.h"
#include "studio/ModelPicker.h"

#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace Studio;

class AssistantPaneTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    ai::EphemeralSecretStore m_secrets;
    std::unique_ptr<ai::ModelCatalog> m_catalog;
    std::unique_ptr<ai::Settings> m_settings;
    std::unique_ptr<DocumentTab> m_tab;
    ScriptedClient m_client;
    std::unique_ptr<ai::Workspace> m_workspace;
    std::unique_ptr<AssistantPane> m_pane;

    // What can be clicked, found the way a person finds it.
    template <typename Button = QAbstractButton>
    static Button *button(const QWidget *in, const QString &name)
    {
        for (Button *candidate : in->findChildren<Button *>())
            if (candidate->isVisible() && (candidate->text() == name || candidate->accessibleName() == name
                                           || candidate->toolTip() == name))
                return candidate;
        return nullptr;
    }
    static bool shows(const QWidget *in, const QString &text)
    {
        for (const QTextEdit *view : in->findChildren<QTextEdit *>())
            if (view->isVisible() && view->toPlainText().contains(text))
                return true;
        for (const QLabel *label : in->findChildren<QLabel *>())
            if (label->isVisible() && label->text().contains(text))
                return true;
        return false;
    }
    void type(const QString &text)
    {
        m_pane->composer()->field()->setPlainText(text);
        QTest::keyClick(m_pane->composer()->field(), Qt::Key_Return);
    }
    QString write(const QString &name, const QByteArray &data)
    {
        const QString path = m_dir->filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            qFatal("cannot write a test file");
        file.write(data);
        return path;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("DownwordTest"));
        QCoreApplication::setApplicationName(QStringLiteral("AssistantPaneTest"));
    }

    void init()
    {
        QSettings().clear();
        m_dir = std::make_unique<QTemporaryDir>();
        storage::setRoot(m_dir->filePath(QStringLiteral("data")));
        m_catalog = std::make_unique<ai::ModelCatalog>();
        m_catalog->setFetch([](const ai::Request &, auto done) {
            done(ai::ModelCatalog::Response{0, {}, QStringLiteral("offline")});
        });
        m_settings = std::make_unique<ai::Settings>(&m_secrets, m_catalog.get());
        m_settings->addProvider(ai::ProviderKind::Ollama);
        m_settings->selectModel(QStringLiteral("test-model"));
        m_settings->makeSelectedDefault();
        m_settings->setConsent(true);
        m_client.script.clear();
        m_client.requests.clear();
        m_client.hold = false;
        m_tab = std::make_unique<DocumentTab>();
        m_tab->replaceMarkdown(QStringLiteral("# Title\n\nFirst paragraph.\n"));
        m_workspace = std::make_unique<ai::Workspace>(m_settings.get(), m_tab.get(), &m_client);
        m_pane = std::make_unique<AssistantPane>(m_settings.get());
        m_pane->resize(320, 700);
        m_pane->show();
        m_pane->setWorkspace(m_workspace.get());
    }

    void cleanup()
    {
        m_pane.reset();
        m_workspace.reset();
        m_tab.reset();
        m_settings.reset();
        m_catalog.reset();
    }

    void proseBlocks()
    {
        const QList<ProseBlock> blocks = ProseBlock::parse(QStringLiteral(
            "Intro line\nsecond line\n\n- one\n  continued\n    - nested\n\n- two\n3) three\n\n## Heading ##\n"
            "```md\n- not a list\n```\n2024. A year"));
        const QList<ProseBlock> expected{
            {ProseBlock::Paragraph, QStringLiteral("Intro line\nsecond line")},
            {ProseBlock::Item, QStringLiteral("one continued"), QStringLiteral("•"), 0},
            {ProseBlock::Item, QStringLiteral("nested"), QStringLiteral("◦"), 1},
            {ProseBlock::Item, QStringLiteral("two"), QStringLiteral("•"), 0},
            {ProseBlock::Item, QStringLiteral("three"), QStringLiteral("3."), 0},
            {ProseBlock::Heading, QStringLiteral("Heading")},
            {ProseBlock::Code, QStringLiteral("- not a list")},
            {ProseBlock::Paragraph, QStringLiteral("2024. A year")}};
        QCOMPARE(blocks.size(), expected.size());
        for (qsizetype i = 0; i < blocks.size(); ++i)
            QVERIFY2(blocks[i] == expected[i], qPrintable(QStringLiteral("%1: %2").arg(i).arg(blocks[i].text)));
        // An unfinished fence is still code while the reply arrives.
        QCOMPARE(ProseBlock::parse(QStringLiteral("```\nhalf")).last().kind, ProseBlock::Code);
    }

    void linksInRepliesAreNotLinks()
    {
        SelectableText text;
        text.setMarkdown(QStringLiteral("See [the **docs**](https://example.com) and ![a chart](x.png)"));
        QCOMPARE(text.toPlainText(), QStringLiteral("See the docs and a chart"));
        for (QTextBlock block = text.document()->begin(); block.isValid(); block = block.next())
            for (auto it = block.begin(); !it.atEnd(); ++it)
                QVERIFY(!it.fragment().charFormat().isAnchor());
    }

    void consentComesFirst()
    {
        m_settings->setConsent(false);
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Before you start")));
        QVERIFY(!m_pane->composer()->isVisible());
        m_pane->send(QStringLiteral("Shorten the selected text"));
        QVERIFY(m_client.requests.isEmpty());

        QTRY_VERIFY(button(m_pane.get(), QStringLiteral("Continue")));
        button(m_pane.get(), QStringLiteral("Continue"))->click();
        QVERIFY(m_settings->hasConsent());
        QVERIFY(m_pane->composer()->isVisible());
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Ask about this document")));
    }

    void aReplyArrivesInPlace()
    {
        m_client.hold = true;
        type(QStringLiteral("What is this?"));
        QTRY_COMPARE(m_client.requests.size(), 1);
        QCOMPARE(m_pane->composer()->field()->toPlainText(), QString());
        QCOMPARE(m_pane->messageViews().size(), 2);
        QTRY_VERIFY(button(m_pane.get(), QStringLiteral("Stop")));
        QTRY_VERIFY(button(m_pane.get(), QStringLiteral("Thinking…")));

        MessageView *reply = m_pane->messageViews().last();
        emit m_client.contentReceived(QStringLiteral("First block.\n\nSecond"));
        QTRY_VERIFY(shows(reply, QStringLiteral("Second")));
        // What is selected stays selected while more arrives.
        SelectableText *first = reply->findChildren<SelectableText *>().first();
        first->selectAll();
        m_client.script = {say(QStringLiteral(" block."))};
        m_client.answer();
        QTRY_VERIFY(!m_workspace->isWorking());
        QCOMPARE(m_pane->messageViews().last(), reply);
        QTRY_VERIFY(shows(reply, QStringLiteral("Second block.")));
        QCOMPARE(reply->findChildren<SelectableText *>().first(), first);
        QCOMPARE(first->textCursor().selectedText(), QStringLiteral("First block."));

        QTRY_VERIFY(button(reply, QStringLiteral("Copy reply")));
        button(reply, QStringLiteral("Copy reply"))->click();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("First block.\n\nSecond block."));
    }

    void stoppingAndFailing()
    {
        m_client.hold = true;
        type(QStringLiteral("Wait"));
        QTRY_COMPARE(m_client.requests.size(), 1);
        button(m_pane.get(), QStringLiteral("Stop"))->click();
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Stopped")));

        m_client.hold = false;
        type(QStringLiteral("Again"));
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("offline")));
        QTRY_VERIFY(button(m_pane.get(), QStringLiteral("Retry")));
        m_client.script = {say(QStringLiteral("Recovered."))};
        button(m_pane.get(), QStringLiteral("Retry"))->click();
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Recovered.")));
        QTRY_VERIFY(!shows(m_pane.get(), QStringLiteral("offline")));
    }

    void changesCanBeShownAndReverted()
    {
        const QString before = m_tab->markdown();
        m_client.script = {edit(3, QStringLiteral("First paragraph."), QStringLiteral("Better paragraph.")),
                           say(QStringLiteral("Done."))};
        type(QStringLiteral("Improve it"));
        QTRY_VERIFY(!m_workspace->isWorking());
        QVERIFY(m_tab->markdown().contains(QStringLiteral("Better")));
        MessageView *reply = m_pane->messageViews().last();
        QTRY_VERIFY(button(reply, QStringLiteral("1 tool call")));
        button(reply, QStringLiteral("1 tool call"))->click();
        QTRY_VERIFY(button(reply, QStringLiteral("Review")));

        // The end of a turn may have left the changes showing already.
        if (m_tab->showsChanges())
            m_tab->hideChanges();
        QTRY_VERIFY(button(reply, QStringLiteral("Show")));
        button(reply, QStringLiteral("Show"))->click();
        QVERIFY(m_tab->showsChanges());
        QTRY_VERIFY(button(reply, QStringLiteral("Hide")));
        m_pane->hide();
        QVERIFY(!m_tab->showsChanges());
        m_pane->show();

        // Once the document moves on, there is nothing exact to show.
        QTextCursor cursor(m_tab->document());
        cursor.insertText(QStringLiteral("x"));
        QTRY_VERIFY(!button(reply, QStringLiteral("Show")));
        m_tab->undo();
        QTRY_VERIFY(button(reply, QStringLiteral("Revert")));
        button(reply, QStringLiteral("Revert"))->click();
        QCOMPARE(m_tab->markdown(), before);
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Restored an earlier version")));
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Earlier changes")));
    }

    void diffFoldsWhatDidNotChange()
    {
        QStringList before;
        for (int i = 1; i <= 20; ++i)
            before.append(QStringLiteral("line %1").arg(i));
        QStringList after = before;
        after[9] = QStringLiteral("changed");
        const QString a = before.join(u'\n'), b = after.join(u'\n');
        const auto rows = DiffView::rows(a, b);
        // A fold, two lines, the change, two lines, a fold.
        QCOMPARE(rows.size(), 8);
        QCOMPARE(rows[3].kind, int(ai::DiffLine::Deletion)); // what was there reads first
        QCOMPARE(rows.first().folded, 7);
        QCOMPARE(rows.last().folded, 8);
        QCOMPARE(rows[1].text, QStringLiteral("line 8"));
        QCOMPARE(DiffView::rows(a, b, {rows.first().first}).size(), 8 - 1 + 7);
    }

    void checkpointsRestore()
    {
        const QString original = m_tab->markdown();
        m_client.script = {edit(3, QStringLiteral("First paragraph."), QStringLiteral("Second try.")),
                           say(QStringLiteral("One.")),
                           edit(3, QStringLiteral("Second try."), QStringLiteral("Third try.")),
                           say(QStringLiteral("Two."))};
        type(QStringLiteral("Change it"));
        QTRY_VERIFY(!m_workspace->isWorking());
        type(QStringLiteral("Once more"));
        QTRY_VERIFY(!m_workspace->isWorking());
        QCOMPARE(m_workspace->checkpoints().size(), 2);

        CheckpointsDialog dialog(m_workspace.get(), {});
        dialog.show();
        QCOMPARE(dialog.selectedId(), m_workspace->checkpoints().last().id);
        QTRY_VERIFY(!button(&dialog, QStringLiteral("Restore This Version"))->isEnabled());
        dialog.select(m_workspace->checkpoints().first().id);
        QTRY_VERIFY(shows(&dialog, QStringLiteral("Second try.")));
        QTRY_VERIFY(button(&dialog, QStringLiteral("Restore This Version"))->isEnabled());
        dialog.select({});
        // The original is shown as it was, not against what came after.
        QTRY_VERIFY(shows(&dialog, QStringLiteral("First paragraph.")));
        QVERIFY(!shows(&dialog, QStringLiteral("Third try.")));
        button(&dialog, QStringLiteral("Restore Original"))->click();
        QCOMPARE(m_tab->markdown(), original);
        QVERIFY(m_workspace->checkpoints().isEmpty());
    }

    void clearingTheHistoryOfOneDocument()
    {
        m_client.script = {edit(3, QStringLiteral("First paragraph."), QStringLiteral("New.")), say(QStringLiteral("Ok."))};
        type(QStringLiteral("Change it"));
        QTRY_VERIFY(!m_workspace->isWorking());
        CheckpointsDialog dialog(m_workspace.get(), {});
        dialog.show();
        button(&dialog, QStringLiteral("Clear history…"))->click();
        button(&dialog, QStringLiteral("Clear History"))->click();
        QVERIFY(m_workspace->checkpoints().isEmpty());
        QVERIFY(m_pane->messageViews().isEmpty());
        QTRY_VERIFY(shows(m_pane.get(), QStringLiteral("Ask about this document")));
        ai::SessionState stored;
        QVERIFY(ai::SessionStore().load(m_workspace->identity(), &stored));
        QVERIFY(stored.isEmpty());
    }

    void chatsAreListedRenamedAndDeleted()
    {
        m_client.script = {say(QStringLiteral("A.")), say(QStringLiteral("B."))};
        type(QStringLiteral("First question"));
        QTRY_VERIFY(!m_workspace->isWorking());
        const QUuid first = m_workspace->currentChatId();
        button(m_pane.get(), QStringLiteral("New chat"))->click();
        type(QStringLiteral("Second question"));
        QTRY_VERIFY(!m_workspace->isWorking());

        auto *list = new ChatList(m_workspace.get(), m_pane.get());
        QPointer<ChatList> guard = list;
        list->openBelow();
        auto *row = list->findChild<QAbstractButton *>(first.toString());
        QVERIFY(row);
        row->setFocus();
        row->findChildren<IconButton *>().first()->click();
        auto *name = list->findChild<QLineEdit *>(QStringLiteral("bareField"));
        for (auto *field : list->findChildren<QLineEdit *>())
            if (field->accessibleName() == QStringLiteral("Chat name"))
                name = field;
        QVERIFY(name);
        name->setText(QStringLiteral("Renamed"));
        QTest::keyClick(name, Qt::Key_Return);
        QTRY_VERIFY(list->findChild<QAbstractButton *>(first.toString()));
        row = list->findChild<QAbstractButton *>(first.toString());
        QCOMPARE(row->accessibleName(), QStringLiteral("Renamed"));

        row->findChildren<IconButton *>().last()->click();
        QTRY_VERIFY(button(list, QStringLiteral("Delete")));
        button(list, QStringLiteral("Cancel"))->click();
        QCOMPARE(m_workspace->chats().size(), 2);
        QTRY_VERIFY(list->findChild<QAbstractButton *>(first.toString()));
        list->findChild<QAbstractButton *>(first.toString())->click();
        QCOMPARE(m_workspace->currentChatId(), first);
        QCOMPARE(m_pane->messageViews().size(), 2);
        QTRY_VERIFY(!guard);
    }

    void draftsStayWithTheirDocument()
    {
        DocumentTab other;
        other.replaceMarkdown(QStringLiteral("Other\n"));
        ai::Workspace otherWorkspace(m_settings.get(), &other, &m_client);
        m_pane->composer()->field()->setPlainText(QStringLiteral("half a thought"));
        m_pane->composer()->addFiles({write(QStringLiteral("notes.txt"), "notes")});
        QTRY_VERIFY(m_pane->composer()->findChild<AttachmentChip *>());
        m_pane->setWorkspace(&otherWorkspace);
        QCOMPARE(m_pane->composer()->field()->toPlainText(), QString());
        QVERIFY(m_pane->composer()->isEmpty());
        m_pane->setWorkspace(m_workspace.get());
        QCOMPARE(m_pane->composer()->field()->toPlainText(), QStringLiteral("half a thought"));
        QVERIFY(!m_pane->composer()->isEmpty());

        m_client.script = {say(QStringLiteral("Read."))};
        QTest::keyClick(m_pane->composer()->field(), Qt::Key_Return);
        QTRY_VERIFY(!m_workspace->isWorking());
        QVERIFY(m_pane->composer()->isEmpty());
        QCOMPARE(m_workspace->messages().first().attachmentIds.size(), 1);
        QTRY_VERIFY(button(m_pane->messageViews().first(), QStringLiteral("Remove from this chat")));
        button(m_pane->messageViews().first(), QStringLiteral("Remove from this chat"))->click();
        QVERIFY(m_workspace->messages().first().attachmentIds.isEmpty());
        QTRY_VERIFY(!button(m_pane->messageViews().first(), QStringLiteral("Remove from this chat")));
        m_pane->setWorkspace(nullptr);
    }

    void droppedFiles()
    {
        QMimeData files;
        files.setUrls({QUrl::fromLocalFile(write(QStringLiteral("a.md"), "# A")),
                       QUrl::fromLocalFile(write(QStringLiteral("b.exe"), "no"))});
        QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_pane.get(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_pane.get(), &drop);
        QTRY_VERIFY(m_pane->composer()->findChild<AttachmentChip *>());
    }

    void tooManyFiles()
    {
        QStringList paths;
        for (int i = 0; i < 11; ++i)
            paths.append(write(QStringLiteral("%1.txt").arg(i), "x"));
        m_pane->composer()->addFiles(paths);
        QTRY_VERIFY(shows(m_pane->composer(), QStringLiteral("no more than 10")));
        QVERIFY(!m_pane->composer()->findChild<AttachmentChip *>());
    }

    void longWordsDoNotWidenThePane()
    {
        const int narrow = m_pane->minimumSizeHint().width();
        m_client.script = {say(QStringLiteral("See ") + QString(300, u'x') + QStringLiteral("\n\n- ") + QString(300, u'y'))};
        type(QString(300, u'z'));
        QTRY_VERIFY(!m_workspace->isWorking());
        QVERIFY(m_pane->minimumSizeHint().width() <= qMax(narrow, 256));
        auto *scroll = m_pane->messageViews().first()->parentWidget();
        QTRY_VERIFY(scroll->width() <= m_pane->width());
        for (auto *text : m_pane->findChildren<SelectableText *>())
            if (text->isVisible()) {
                // Every wrapped line shows.
                QVERIFY(text->height() >= text->heightForWidth(text->width()));
                QVERIFY(text->mapTo(m_pane.get(), QPoint(text->width(), 0)).x() <= m_pane->width());
            }
    }

    void readingBackIsNotInterrupted()
    {
        QStringList lines;
        for (int i = 0; i < 80; ++i)
            lines.append(QStringLiteral("Paragraph %1").arg(i));
        m_client.script = {say(lines.join(QStringLiteral("\n\n")))};
        type(QStringLiteral("Talk"));
        QTRY_VERIFY(!m_workspace->isWorking());
        QScrollBar *bar = nullptr;
        for (auto *area : m_pane->findChildren<QScrollArea *>())
            if (area->isAncestorOf(m_pane->messageViews().first()))
                bar = area->verticalScrollBar();
        QVERIFY(bar);
        QTRY_VERIFY(bar->maximum() > 200 && bar->value() == bar->maximum());
        QTRY_VERIFY(!button(m_pane.get(), QStringLiteral("Latest")));

        m_client.hold = true;
        type(QStringLiteral("More"));
        QTRY_COMPARE(m_client.requests.size(), 2);
        QTRY_VERIFY(bar->value() == bar->maximum());
        bar->setValue(50);
        QTRY_VERIFY(button(m_pane.get(), QStringLiteral("Latest")));
        emit m_client.contentReceived(lines.join(QStringLiteral("\n\n")));
        QTRY_VERIFY(shows(m_pane->messageViews().last(), QStringLiteral("Paragraph 79")));
        QTest::qWait(30);
        QCOMPARE(bar->value(), 50);
        button(m_pane.get(), QStringLiteral("Latest"))->click();
        QTRY_VERIFY(bar->value() == bar->maximum());
        m_workspace->stop();
    }

    void choosingAModelForThisChat()
    {
        m_pane->showModels(true);
        auto *picker = m_pane->findChild<ModelPicker *>();
        QVERIFY(picker && picker->isVisible());
        emit picker->chosen(m_settings->defaultId(), QStringLiteral("other-model"));
        QCOMPARE(m_workspace->effectiveConfiguration().resolvedModel(), QStringLiteral("other-model"));
        QCOMPARE(m_settings->defaultConfiguration().resolvedModel(), QStringLiteral("test-model"));
        QTRY_VERIFY(!m_pane->findChild<ModelPicker *>());
    }

    void contextReadings()
    {
        const ai::Configuration configuration = m_settings->defaultConfiguration();
        const ContextReading unknown(*m_settings, configuration, ai::TokenUsage{100, 5, false});
        QVERIFY(unknown.isAssumed());
        QCOMPARE(unknown.label(), QStringLiteral("?"));
        QVERIFY(!unknown.isNearLimit());

        m_settings->setContextOverride(100'000);
        const ContextReading empty(*m_settings, configuration, {});
        QCOMPARE(empty.label(), QString());
        const ContextReading low(*m_settings, configuration, ai::TokenUsage{empty.available / 2, 5, false});
        QCOMPARE(low.label(), QStringLiteral("50%"));
        QVERIFY(low.tint() == &Palette::accent);
        const ContextReading high(*m_settings, configuration, ai::TokenUsage{int(empty.available * .8), 5, false});
        QVERIFY(high.isNearLimit() && high.tint() == &Palette::warning);
        const ContextReading over(*m_settings, configuration, ai::TokenUsage{empty.available * 2, 5, false});
        QCOMPARE(over.label(), QStringLiteral("100%"));
        QVERIFY(over.tint() == &Palette::removed);
    }

    void instructionFilesOfferSuggestions()
    {
        auto *suggest = [this] {
            for (auto *b : m_pane->composer()->findChildren<IconButton *>())
                if (b->iconName() == QStringLiteral("checklist"))
                    return b;
            return static_cast<IconButton *>(nullptr);
        }();
        QVERIFY(suggest && !suggest->isVisible());
        QString error;
        QVERIFY2(m_tab->load(write(QStringLiteral("AGENTS.md"), "# Rules\n"), &error), qPrintable(error));
        m_workspace->bind();
        m_pane->composer()->refresh();
        QVERIFY(suggest->isVisible());
        m_pane->composer()->field()->setPlainText(QStringLiteral("Please"));
        m_pane->composer()->appendText(QStringLiteral("Check it"));
        QCOMPARE(m_pane->composer()->field()->toPlainText(), QStringLiteral("Please\n\nCheck it"));
    }
};

QTEST_MAIN(AssistantPaneTest)
#include "AssistantPaneTest.moc"
