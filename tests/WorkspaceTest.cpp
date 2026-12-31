#include "DocumentTab.h"
#include "Export.h"
#include "ScriptedClient.h"
#include "ai/AttachmentImport.h"
#include "ai/ModelCatalog.h"
#include "ai/SecretStore.h"
#include "ai/Workspace.h"
#include "markdown/Parser.h"
#include "storage/Storage.h"

#include <QImage>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <zlib.h>

using namespace ai;

namespace {

// A zip archive holding one deflated file.
QByteArray zipOf(const QByteArray &name, const QByteArray &data)
{
    QByteArray packed(compressBound(data.size()) + 16, 0);
    z_stream stream = {};
    deflateInit2(&stream, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));
    stream.avail_in = uInt(data.size());
    stream.next_out = reinterpret_cast<Bytef *>(packed.data());
    stream.avail_out = uInt(packed.size());
    deflate(&stream, Z_FINISH);
    packed.truncate(qsizetype(stream.total_out));
    deflateEnd(&stream);

    QByteArray zip;
    const auto put = [&zip](quint32 value, int bytes) {
        for (int i = 0; i < bytes; ++i)
            zip.append(char(value >> (8 * i)));
    };
    const auto shared = [&] {
        put(20, 2);
        put(0, 2);
        put(8, 2);
        put(0, 4);
        put(0, 4);
        put(quint32(packed.size()), 4);
        put(quint32(data.size()), 4);
        put(quint32(name.size()), 2);
        put(0, 2);
    };
    put(0x04034B50, 4);
    shared();
    zip += name + packed;
    const quint32 directory = quint32(zip.size());
    put(0x02014B50, 4);
    put(20, 2);
    shared();
    put(0, 2); // comment, disk, attributes, offset
    put(0, 2);
    put(0, 2);
    put(0, 4);
    put(0, 4);
    zip += name;
    const quint32 size = quint32(zip.size()) - directory;
    put(0x06054B50, 4);
    put(0, 4);
    put(1, 2);
    put(1, 2);
    put(size, 4);
    put(directory, 4);
    put(0, 2);
    return zip;
}

const QString kStart = QStringLiteral("One\n\nTwo\n\nThree\n");

} // namespace

class WorkspaceTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    EphemeralSecretStore m_secrets;
    std::unique_ptr<ModelCatalog> m_catalog;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<DocumentTab> m_tab;
    bool m_holdLookups = false;
    QList<std::function<void()>> m_lookups; // answers what was held
    ScriptedClient m_client;

    QString write(const QString &name, const QByteArray &data)
    {
        const QString path = m_dir->filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            qFatal("cannot write a test file");
        file.write(data);
        return path;
    }

    std::unique_ptr<Workspace> workspace()
    {
        return std::make_unique<Workspace>(m_settings.get(), m_tab.get(), &m_client);
    }

    void load(const QString &name, const QByteArray &data)
    {
        QString error;
        QVERIFY2(m_tab->load(write(name, data), &error), qPrintable(error));
    }

    // Why a message was refused, or an empty string when it went out.
    static QString send(Workspace &workspace, const QString &text, const QList<QUuid> &existing = {},
                        const QList<Attachment> &added = {})
    {
        QString reason = QStringLiteral("no answer");
        workspace.send(text, existing, added, [&reason](bool sent, const QString &error) {
            reason = sent ? QString() : error.isEmpty() ? QStringLiteral("dropped") : error;
        });
        return reason;
    }

    void complete(Workspace &workspace, const QString &text, const QList<Completion> &script)
    {
        m_client.script = script;
        QCOMPARE(send(workspace, text), QString());
        QTRY_VERIFY(!workspace.isWorking());
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("DownwordTest"));
        QCoreApplication::setApplicationName(QStringLiteral("WorkspaceTest"));
    }

    void init()
    {
        QSettings().clear();
        m_dir = std::make_unique<QTemporaryDir>();
        storage::setRoot(m_dir->filePath(QStringLiteral("data")));
        m_catalog = std::make_unique<ModelCatalog>();
        m_holdLookups = false;
        m_lookups.clear();
        m_catalog->setFetch([this](const Request &, auto done) {
            const auto answer = [done] { done(ModelCatalog::Response{0, {}, QStringLiteral("offline")}); };
            if (m_holdLookups)
                m_lookups.append(answer);
            else
                answer();
        });
        m_settings = std::make_unique<Settings>(&m_secrets, m_catalog.get());
        const QList<Configuration> configurations = m_settings->configurations();
        for (Configuration configuration : configurations)
            if (configuration.provider == ProviderKind::Ollama) {
                configuration.model = QStringLiteral("test-model");
                m_settings->update(configuration);
                m_settings->select(configuration.id);
                m_settings->makeSelectedDefault();
            }
        QCOMPARE(m_settings->defaultConfiguration().provider, ProviderKind::Ollama);
        m_tab = std::make_unique<DocumentTab>();
        m_client.script.clear();
        m_client.requests.clear();
        m_client.hold = false;
        load(QStringLiteral("doc.md"), kStart.toUtf8());
    }

    void cleanup()
    {
        m_tab.reset();
        m_settings.reset();
        m_catalog.reset();
        storage::setRoot({});
    }

    void anotherDocumentDropsARequestStillBeingPrepared()
    {
        auto w = workspace();
        m_holdLookups = true;
        int dropped = 0;
        w->send(QStringLiteral("Go"), {}, {}, [&dropped](bool sent, const QString &error) {
            dropped += !sent && error.isEmpty();
        });
        QVERIFY(w->isWorking());
        load(QStringLiteral("other.md"), "Other\n");
        QVERIFY(!w->isWorking());
        while (!m_lookups.isEmpty())
            m_lookups.takeFirst()();
        QCOMPARE(dropped, 1);
        QVERIFY(m_client.requests.isEmpty());
        QVERIFY(w->messages().isEmpty());
        QVERIFY(!m_tab->isLocked());
    }

    void aTurnEditsAsOneStepAndRecordsAVersion()
    {
        auto w = workspace();
        complete(*w, "Rework it", {edit(1, "One", "First"), edit(3, "Two", "- a\n- b"), say("Done.")});

        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\n- a\n- b\n\nThree\n"));
        QVERIFY(!m_tab->isLocked());
        QCOMPARE(w->messages().size(), 2);
        const Message reply = w->messages().last();
        QCOMPARE(reply.status, Message::Complete);
        QCOMPARE(reply.text(), QStringLiteral("Done."));
        QCOMPARE(w->checkpoints().size(), 1);
        QVERIFY(reply.change);
        QCOMPARE(reply.change->checkpointId, w->checkpoints().first().id);
        QCOMPARE(w->checkpoints().first().before, kStart);
        QCOMPARE(w->checkpoints().first().after, m_tab->markdown());
        QCOMPARE(w->currentTitle(), QStringLiteral("Rework it"));

        m_tab->undo();
        QCOMPARE(m_tab->markdown(), kStart);
        QVERIFY(!m_tab->document()->isUndoAvailable());
    }

    void stoppingUndoesTheTurn()
    {
        auto w = workspace();
        m_client.script = {edit(1, "One", "First")};
        m_client.hold = true;
        QCOMPARE(send(*w, "Go"), QString());
        QTRY_COMPARE(m_client.requests.size(), 1);
        m_client.answer();
        QTRY_COMPARE(m_client.requests.size(), 2);
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThree\n"));
        QVERIFY(m_tab->isLocked());
        QCOMPARE(send(*w, "Again"), QStringLiteral("Wait for the current response to finish."));

        w->stop();
        QCOMPARE(m_tab->markdown(), kStart);
        QVERIFY(!m_tab->isLocked());
        QVERIFY(!w->canRetry());
        QVERIFY(w->checkpoints().isEmpty());
        QCOMPARE(w->messages().last().failure, QStringLiteral("Stopped before the assistant replied."));

        // A late answer changes nothing.
        m_client.script = {edit(1, "One", "Late")};
        m_client.answer();
        QCoreApplication::processEvents();
        QCOMPARE(m_tab->markdown(), kStart);
    }

    void aFailedTurnKeepsCompleteRoundsAndRetries()
    {
        auto w = workspace();
        complete(*w, "Go", {edit(1, "One", "First")}); // the second request fails
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThree\n"));
        QCOMPARE(w->messages().last().status, Message::Failed);
        QCOMPARE(w->messages().last().failure, QStringLiteral("offline"));
        QVERIFY(w->canRetry());
        QCOMPARE(w->checkpoints().size(), 1);
        const QUuid version = w->checkpoints().first().id;

        w.reset(); // what is needed to continue is saved
        w = workspace();
        QVERIFY(w->canRetry());
        m_client.script = {edit(5, "Three", "Third"), say("Finished.")};
        w->retry();
        QTRY_VERIFY(!w->isWorking());
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThird\n"));
        QCOMPARE(w->checkpoints().size(), 1);
        QCOMPARE(w->checkpoints().first().id, version);
        QCOMPARE(w->checkpoints().first().before, kStart);
        QCOMPARE(w->messages().size(), 2);
        QVERIFY(!w->canRetry());
    }

    void aTurnThatFailsAtOnceRetries()
    {
        auto w = workspace();
        complete(*w, "Go", {});
        QCOMPARE(w->messages().last().status, Message::Failed);
        QVERIFY(w->checkpoints().isEmpty());
        QVERIFY(w->canRetry());
        m_client.script = {say("Here now.")};
        w->retry();
        QTRY_VERIFY(!w->isWorking());
        QCOMPARE(w->messages().last().text(), QStringLiteral("Here now."));
        QCOMPARE(w->messages().last().status, Message::Complete);
    }

    void retryIsRefusedOnceTheDocumentChanged()
    {
        auto w = workspace();
        complete(*w, "Go", {edit(1, "One", "First")});
        QVERIFY(w->canRetry());
        QTextCursor(m_tab->document()).insertText(QStringLiteral("My "));
        w->retry();
        QTRY_VERIFY(!w->isWorking());
        QVERIFY(!w->canRetry());
        QVERIFY(w->messages().last().failure.contains(QStringLiteral("document changed")));
    }

    void theRoundLimitCanBeRaised()
    {
        Configuration configuration = m_settings->defaultConfiguration();
        configuration.maxToolCallRounds = 1;
        m_settings->update(configuration);
        auto w = workspace();
        complete(*w, "Go", {edit(1, "One", "First")});
        QVERIFY(w->canContinueAfterRoundLimit());
        QCOMPARE(w->messages().last().roundLimit->maximum, 1);

        m_client.script = {edit(3, "Two", "Second"), say("Done.")};
        w->retry(5);
        QTRY_VERIFY(!w->isWorking());
        QCOMPARE(w->messages().last().status, Message::Complete);
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nSecond\n\nThree\n"));
    }

    void restoringDropsLaterVersions()
    {
        auto w = workspace();
        complete(*w, "Go", {edit(1, "One", "First"), say("Done.")});
        complete(*w, "Go", {edit(3, "Two", "Second"), say("Done.")});
        QCOMPARE(w->checkpoints().size(), 2);
        w->restore(w->checkpoints().first().id);
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThree\n"));
        QCOMPARE(w->checkpoints().size(), 1);
        QVERIFY(w->messages().last().isRestoration());
        w->restore({});
        QCOMPARE(m_tab->markdown(), kStart);
        QVERIFY(w->checkpoints().isEmpty());
        m_tab->undo();
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThree\n"));
    }

    void chatsAreSavedWithTheirUsage()
    {
        auto w = workspace();
        Completion reply = say("Hello.");
        reply.usage = {100, 7, 107};
        complete(*w, "First chat", {reply});
        const QUuid first = w->currentChatId();
        w->newChat();
        QVERIFY(!w->usage());
        w->newChat(); // an empty chat is already new
        QCOMPARE(w->chats().size(), 2);
        complete(*w, "Second chat", {say("Second.")});
        w->renameChat(w->currentChatId(), QStringLiteral(" Renamed "));

        w.reset();
        w = workspace();
        QCOMPARE(w->chats().size(), 2);
        QCOMPARE(w->currentTitle(), QStringLiteral("Renamed"));
        w->switchChat(first);
        QCOMPARE(w->currentTitle(), QStringLiteral("First chat"));
        QVERIFY(w->usage());
        QCOMPARE(w->usage()->promptTokens, 100);
        w->deleteChat(first);
        QCOMPARE(w->currentTitle(), QStringLiteral("Renamed"));
        w->deleteChat(w->currentChatId());
        QVERIFY(w->currentChatId().isNull());
    }

    void earlierTurnsAreSentWithoutToolTraffic()
    {
        auto w = workspace();
        complete(*w, "Change it", {edit(1, "One", "First"), say("Changed it.")});
        complete(*w, "Sure?", {say("Yes.")});
        const QList<ChatMessage> sent = m_client.requests.last();
        QCOMPARE(sent.first().role, QStringLiteral("system"));
        QStringList contents;
        for (const ChatMessage &message : sent) {
            QVERIFY(message.toolCalls.isEmpty());
            contents.append(message.content);
        }
        QVERIFY(contents.contains(QStringLiteral("Change it")));
        QVERIFY(contents.contains(QStringLiteral("Changed it.")));
        QVERIFY(sent.last().content.contains(QStringLiteral("Sure?")));
    }

    void aSummaryStandsInForEarlierTurns()
    {
        Message empty;
        empty.role = Message::Assistant;
        Message reply;
        reply.role = Message::Assistant;
        reply.appendProse(QStringLiteral("Answer"));
        const QList<Message> messages{Message::user("Opening"), reply, Message::user("Middle"), empty,
                                      Message::user("Latest")};
        const QList<ChatMessage> history = Workspace::buildHistory(messages, QStringLiteral("They agreed."), 3);
        QCOMPARE(history.size(), 3);
        QCOMPARE(history[0].content, QStringLiteral("Opening"));
        QCOMPARE(history[1].role, QStringLiteral("assistant"));
        QVERIFY(history[1].content.endsWith(QStringLiteral("\nThey agreed.")));
        QCOMPARE(history[2].content, QStringLiteral("Latest"));
        QCOMPARE(Workspace::buildHistory(messages, {}, 0).size(), 4);
    }

    void attachmentsAreCheckedSharedAndPruned()
    {
        auto w = workspace();
        const Attachment facts =
            AttachmentImport::read(write(QStringLiteral("facts.txt"), "The sky is green.")).attachment.value();
        QCOMPARE(send(*w, "  ", {}, {facts}), QStringLiteral("Write a request before sending attachments."));
        QCOMPARE(send(*w, "Use it", {}, {facts, facts}),
                 QStringLiteral("Each file can be attached only once per message."));
        QCOMPARE(send(*w, "Use it", {QUuid::createUuid()}),
                 QStringLiteral("One or more attachments are no longer available."));
        QCOMPARE(send(*w, "Use it", {}, QList<Attachment>(11, facts)),
                 QStringLiteral("Add no more than 10 files to one message."));
        QVERIFY(w->messages().isEmpty());

        m_client.script = {say("Read."), say("Read.")};
        QCOMPARE(send(*w, "Use it", {}, {facts}), QString());
        QTRY_VERIFY(!w->isWorking());
        QVERIFY(m_client.requests.last().last().content.contains(QStringLiteral("The sky is green.")));
        const QUuid first = w->currentChatId();
        w->newChat();
        QCOMPARE(w->reusableAttachments().size(), 1);
        QCOMPARE(send(*w, "Again", {facts.id}), QString());
        QTRY_VERIFY(!w->isWorking());

        QVERIFY(w->removeAttachment(w->messages().first().id, facts.id));
        QVERIFY(w->messages().first().attachmentIds.isEmpty());
        QCOMPARE(w->attachments({facts.id}).size(), 1); // the first chat still has it
        w->deleteChat(first);
        QVERIFY(w->attachments({facts.id}).isEmpty());
    }

    void imagesAreScaledSavedAndSentAgain()
    {
        QImage image(3000, 30, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(m_dir->filePath(QStringLiteral("wide.jpg"))));
        const AttachmentImport import = AttachmentImport::read(m_dir->filePath(QStringLiteral("wide.jpg")));
        QVERIFY2(import.attachment, qPrintable(import.error));
        QCOMPARE(import.attachment->width, 2048);
        QCOMPARE(import.attachment->mediaType, QStringLiteral("image/jpeg"));

        auto w = workspace();
        m_client.script = {say("Red.")};
        QCOMPARE(send(*w, "What is it?", {}, {*import.attachment}), QString());
        QTRY_VERIFY(!w->isWorking());
        w.reset();
        w = workspace();
        complete(*w, "Sure?", {say("Still red.")});
        bool sentImage = false;
        for (const ChatMessage &message : m_client.requests.last())
            for (const ContentPart &part : message.parts)
                sentImage |= part.kind == ContentPart::Image && part.imageData == import.attachment->imageData;
        QVERIFY(sentImage);
    }

    void historyFollowsTheDocument()
    {
        auto w = workspace();
        complete(*w, "About doc", {say("Hi.")});

        QString error;
        QVERIFY(m_tab->saveAs(m_dir->filePath(QStringLiteral("moved.md")), &error));
        QCOMPARE(w->currentTitle(), QStringLiteral("About doc"));
        load(QStringLiteral("other.md"), "Other\n");
        QVERIFY(w->chats().isEmpty());
        QVERIFY(m_tab->load(m_dir->filePath(QStringLiteral("moved.md")), &error));
        QCOMPARE(w->currentTitle(), QStringLiteral("About doc"));
        QVERIFY(m_tab->load(m_dir->filePath(QStringLiteral("doc.md")), &error));
        QVERIFY(w->chats().isEmpty());
    }

    void savingUnderAnotherNameKeepsTheOpenChatAndTurn()
    {
        auto w = workspace();
        complete(*w, "Older", {say("Hi.")});
        const QUuid older = w->currentChatId();
        w->newChat();
        complete(*w, "Newer", {say("Hi.")});
        w->switchChat(older);
        QString error;
        QVERIFY(m_tab->saveAs(m_dir->filePath(QStringLiteral("moved.md")), &error));
        QCOMPARE(w->currentChatId(), older);

        m_client.hold = true;
        m_client.script = {edit(1, "One", "First"), say("Done.")};
        m_client.requests.clear();
        QCOMPARE(send(*w, "Go"), QString());
        QTRY_COMPARE(m_client.requests.size(), 1);
        QVERIFY(m_tab->saveAs(m_dir->filePath(QStringLiteral("again.md")), &error));
        QVERIFY(w->isWorking());
        m_client.answer();
        QTRY_COMPARE(m_client.requests.size(), 2);
        m_client.answer();
        QTRY_VERIFY(!w->isWorking());
        QCOMPARE(w->messages().last().status, Message::Complete);
        QCOMPARE(m_tab->markdown(), QStringLiteral("First\n\nTwo\n\nThree\n"));
    }

    void anotherDocumentEndsTheTurn()
    {
        auto w = workspace();
        m_client.hold = true;
        m_client.script = {edit(1, "One", "First")};
        QCOMPARE(send(*w, "Go"), QString());
        QTRY_COMPARE(m_client.requests.size(), 1);
        m_client.answer();
        load(QStringLiteral("other.md"), "One\n");
        QVERIFY(!w->isWorking());
        QVERIFY(!m_tab->isLocked());
        m_client.script = {edit(1, "One", "Wrong")};
        m_client.answer();
        QCoreApplication::processEvents();
        QCOMPARE(m_tab->markdown(), QStringLiteral("One\n"));
    }

    void anUntitledDocumentLeavesNothing()
    {
        m_tab = std::make_unique<DocumentTab>();
        auto w = workspace();
        complete(*w, "Hello", {say("Hi.")});
        w->flush();
        QCOMPARE(SessionStore().identities().size(), 1);
        w->discardUntitledSession();
        w.reset();
        QVERIFY(SessionStore().identities().isEmpty());
    }

    void clearingReachesEveryOpenDocument()
    {
        auto w = workspace();
        complete(*w, "Go", {edit(1, "One", "First"), say("Done.")});

        DocumentTab otherTab;
        QString error;
        QVERIFY(otherTab.load(write(QStringLiteral("other.md"), "Other\n"), &error));
        ScriptedClient otherClient;
        otherClient.script = {say("Hi.")};
        Workspace other(m_settings.get(), &otherTab, &otherClient);
        QCOMPARE(send(other, "Hello"), QString());
        QTRY_VERIFY(!other.isWorking());

        QVERIFY(w->clearAllHistory(false));
        other.forgetClearedHistory(false);
        other.flush();
        w->flush();
        QVERIFY(w->chats().isEmpty());
        QVERIFY(other.chats().isEmpty());
        QCOMPARE(w->checkpoints().size(), 1);
        QCOMPARE(SessionStore().identities(), QStringList{w->identity()});
        QVERIFY(w->clearAllHistory(true));
        QVERIFY(w->checkpoints().isEmpty());
        QVERIFY(SessionStore().identities().isEmpty());
    }

    void aChatKeepsItsOwnModel()
    {
        auto w = workspace();
        const QString before = m_settings->defaultConfiguration().model;
        w->selectConfiguration(m_settings->defaultId(), QStringLiteral("other-model"));
        QCOMPARE(w->effectiveConfiguration().model, QStringLiteral("other-model"));
        QCOMPARE(m_settings->defaultConfiguration().model, before);
    }

    void pdfTextIsRead()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("pdftotext")).isEmpty())
            QSKIP("pdftotext isn't installed");
        const QString path = m_dir->filePath(QStringLiteral("a.pdf"));
        QString error;
        QVERIFY(Export::write(md::parseDocument(QStringLiteral("# Café\n\nFirst page\n\n") + QStringLiteral("line\n\n").repeated(80)
                                                + QStringLiteral("The end\n")),
                              Export::Format::Pdf, path, &error, DocumentPreferences()));
        const AttachmentImport import = AttachmentImport::read(path);
        QVERIFY2(import.attachment, qPrintable(import.error));
        QVERIFY(import.attachment->text.contains(QStringLiteral("Café")));
        QVERIFY(import.attachment->text.contains(QStringLiteral("The end")));
        QCOMPARE(AttachmentImport::read(write(QStringLiteral("b.pdf"), "%PDF-1.4 broken")).error,
                 QStringLiteral("The PDF could not be read or is password protected."));
    }

    void textFilesAreRead()
    {
        const auto textOf = [this](const QString &name, const QByteArray &data) {
            const AttachmentImport import = AttachmentImport::read(write(name, data));
            return import.attachment ? import.attachment->text : import.error;
        };
        QCOMPARE(textOf("a.txt", "\r\nOne\r\nTwo\r"), QStringLiteral("One\nTwo"));
        QCOMPARE(textOf("a.md", QByteArray("\xff\xfeH\0i\0", 6)), QStringLiteral("Hi"));
        QCOMPARE(textOf("a.txt", QByteArray("H\0i\0", 4)), QStringLiteral("Hi"));
        QCOMPARE(textOf("a.txt", "caf\xe9"), QStringLiteral("The text encoding could not be read."));
        QCOMPARE(textOf("a.txt", " \n"), QStringLiteral("The file contains no text."));
        QCOMPARE(textOf("a.zip", "x"), QStringLiteral("Choose a supported text, Markdown, PDF, DOCX, or image file."));
        QVERIFY(textOf("a.doc", "x").contains(QStringLiteral("Legacy .doc")));
        QCOMPARE(AttachmentImport::read(m_dir->path()).error, QStringLiteral("The selected item is not a file."));
    }

    void wordDocumentsAreRead()
    {
        const QByteArray xml = "<w:document xmlns:w=\"w\"><w:body>"
                               "<w:p><w:pPr><w:tabs><w:tab/></w:tabs></w:pPr><w:r><w:t>Hello </w:t></w:r>"
                               "<w:r><w:t>there</w:t><w:tab/><w:t>x</w:t></w:r></w:p>"
                               "<w:p><w:r><w:t>Next</w:t></w:r></w:p></w:body></w:document>";
        const QByteArray zip = zipOf("word/document.xml", xml);
        const AttachmentImport good = AttachmentImport::read(write(QStringLiteral("a.docx"), zip));
        QVERIFY2(good.attachment, qPrintable(good.error));
        QCOMPARE(good.attachment->text, QStringLiteral("Hello there\tx\nNext"));

        const auto errorOf = [this](const QByteArray &data) {
            return AttachmentImport::read(write(QStringLiteral("b.docx"), data)).error;
        };
        const QString unreadable = QStringLiteral("The Word document could not be read.");
        QCOMPARE(errorOf("not a zip"), unreadable);
        QCOMPARE(errorOf(zipOf("other.xml", xml)), unreadable);
        for (qsizetype cut = 0; cut < zip.size(); cut += 7)
            QCOMPARE(errorOf(zip.left(cut)), unreadable);
        QVERIFY(errorOf(zipOf("word/document.xml", QByteArray(26 * 1024 * 1024, ' ')))
                    .contains(QStringLiteral("expands beyond")));
    }

    void contextIsTheSelectionOrTheObjectAtTheCursor()
    {
        load(QStringLiteral("doc.md"), "# Title\n\n- one\n- two\n\nText\n\n| a |\n| --- |\n| b |\n");
        const auto at = [this](const QString &text) {
            QTextCursor cursor = m_tab->document()->find(text, 0, QTextDocument::FindWholeWords);
            cursor.clearSelection();
            m_tab->setTextCursor(cursor);
            return m_tab->assistantContext(1000).text.trimmed();
        };
        QCOMPARE(at("Title"), QStringLiteral("# Title"));
        QCOMPARE(at("two"), QStringLiteral("- one\n- two"));
        QCOMPARE(at("Text"), QStringLiteral("Text"));
        QCOMPARE(at("b"), QStringLiteral("| a |\n| --- |\n| b |"));

        m_tab->setTextCursor(m_tab->document()->find(QStringLiteral("Text")));
        const InitialContext context = m_tab->assistantContext(2);
        QCOMPARE(context.kind, InitialContext::Selection);
        QCOMPARE(context.text, QStringLiteral("Te"));
        QVERIFY(context.truncated);
        DocumentTab empty;
        QCOMPARE(empty.assistantContext(100).kind, InitialContext::EmptyDocument);
    }
};

QTEST_MAIN(WorkspaceTest)
#include "WorkspaceTest.moc"
