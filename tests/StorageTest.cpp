#include "ai/Session.h"
#include "storage/Storage.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace storage;

namespace {

ai::SessionState sampleState(const QString &text = QStringLiteral("Hello"))
{
    ai::Chat chat;
    chat.title = QStringLiteral("First chat");
    chat.transcript = {ai::Message::user(text)};
    ai::Checkpoint checkpoint;
    checkpoint.request = text;
    checkpoint.before = QStringLiteral("# Before");
    checkpoint.after = QStringLiteral("# After");
    ai::SessionState state;
    state.chats = {chat};
    state.checkpoints = {checkpoint};
    return state;
}

ai::Attachment image()
{
    ai::Attachment attachment;
    attachment.filename = QStringLiteral("photo.png");
    attachment.format = ai::Attachment::Image;
    attachment.mediaType = QStringLiteral("image/png");
    attachment.width = attachment.height = 4;
    attachment.assetExtension = QStringLiteral("png");
    attachment.imageData = "png-bytes";
    return attachment;
}

void touchFile(const QString &path)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("text");
}

} // namespace

class StorageTest : public QObject
{
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> m_dir;

    QString path(const QString &name) const { return m_dir->filePath(name); }
    QString key(const QString &name) const { return identity::key(path(name), {}); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        setRoot(path("data"));
    }
    void cleanup() { setRoot({}); }

    void writingReplacesTheFileAndLeavesNothingElse()
    {
        const QString file = path("data/note.json");
        QVERIFY(writeFile(file, "first"));
        QVERIFY(writeFile(file, "second"));
        QByteArray read;
        QVERIFY(readFile(file, &read));
        QCOMPARE(read, QByteArray("second"));
        QCOMPARE(QFile::permissions(file) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        QCOMPARE(QDir(path("data")).entryList(QDir::Files | QDir::Hidden), QStringList{"note.json"});

        QVERIFY(QDir().mkpath(path("data/folder")));
        QString error;
        QVERIFY(!writeFile(path("data/folder"), "third", &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(QDir(path("data")).entryList(QDir::Files | QDir::Hidden), QStringList{"note.json"});
    }

    void identityFollowsThePath()
    {
        touchFile(path("notes/a.md"));
        QVERIFY(QFile::link(path("notes"), path("linked")));
        QCOMPARE(key("linked/a.md"), key("notes/a.md"));
        QCOMPARE(key("linked/new.md"), key("notes/new.md")); // not on disk yet
        QVERIFY(key("notes/a.md") != key("notes/b.md"));
        QVERIFY(identity::isUntitled(identity::key({}, QUuid::createUuid())));
    }

    void missingFolderIsNotAMissingFile()
    {
        touchFile(path("docs/a.md"));
        QCOMPARE(IdentityRecord::make(path("docs/a.md")).documentExists(), true);
        QCOMPARE(IdentityRecord::make(path("docs/gone.md")).documentExists(), false);
        QCOMPARE(IdentityRecord::make(path("unmounted/a.md")).documentExists(), std::nullopt);
    }

    void sessionRoundTrip()
    {
        ai::SessionState state = sampleState();
        ai::Chat &chat = state.chats[0];
        ai::Attachment text;
        text.filename = QStringLiteral("brief.txt");
        text.text = QStringLiteral("Größe\nzwei");
        state.attachments = {text};
        chat.transcript[0].attachmentIds = {text.id};
        ai::Message reply;
        reply.role = ai::Message::Assistant;
        reply.parts = {{ai::MessagePart::Context, "Context"},
                       {ai::MessagePart::Tool, "Reading"},
                       {ai::MessagePart::Prose, "Done"}};
        reply.status = ai::Message::Failed;
        reply.failure = QStringLiteral("Offline");
        reply.change = ai::ChangeSummary{3, 1, state.checkpoints[0].id};
        reply.roundLimit = ai::RoundLimit{20, 20};
        chat.transcript.append(reply);
        chat.contextSummary = QStringLiteral("Earlier");
        chat.summarizedCount = 1;
        chat.model = QStringLiteral("m");
        chat.usage = ai::TokenUsage{120, 30, false};
        ai::ResumeState resume;
        resume.request = QStringLiteral("Hello");
        resume.agent.messages = {{"user", "Hello"}};
        resume.agent.draft = QStringLiteral("draft");
        resume.agent.completedRounds = 2;
        resume.baseline = QStringLiteral("base");
        chat.resume = resume;

        const ai::SessionStore store;
        QString error;
        QVERIFY2(store.save(state, "file-a", &error), qPrintable(error));
        ai::SessionState loaded;
        QVERIFY2(ai::SessionStore().load("file-a", &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.chats.size(), 1);
        const ai::Chat &back = loaded.chats[0];
        QCOMPARE(back.id, chat.id);
        QCOMPARE(back.updatedAt.toMSecsSinceEpoch(), chat.updatedAt.toMSecsSinceEpoch());
        QCOMPARE(back.transcript[1].failure, QStringLiteral("Offline"));
        QCOMPARE(back.transcript[1].parts.size(), 3);
        QCOMPARE(back.transcript[1].change->checkpointId, state.checkpoints[0].id);
        QCOMPARE(back.transcript[1].roundLimit->maximum, 20);
        QCOMPARE(back.summarizedCount, 1);
        QCOMPARE(back.usage->total(), 150);
        QCOMPARE(back.resume->agent.messages, resume.agent.messages);
        QCOMPARE(back.resume->agent.completedRounds, 2);
        QCOMPARE(loaded.attachments[0].text, text.text);
        QCOMPARE(loaded.checkpoints[0].after, QStringLiteral("# After"));
        QCOMPARE(QFile::permissions(aiSessions() + "/file-a/index.json") & QFile::ReadOther,
                 QFile::Permissions());
    }

    void interruptedReplyLoadsAsFinished()
    {
        ai::SessionState state = sampleState();
        ai::Message reply;
        reply.role = ai::Message::Assistant;
        reply.status = ai::Message::Streaming;
        state.chats[0].transcript.append(reply);
        reply.parts = {{ai::MessagePart::Prose, "Partly"}};
        state.chats[0].transcript.append(reply);
        const ai::SessionStore store;
        QVERIFY(store.save(state, "file-a"));
        QVERIFY(store.load("file-a", &state));
        QCOMPARE(state.chats[0].transcript[1].status, ai::Message::Failed);
        QCOMPARE(state.chats[0].transcript[2].status, ai::Message::Stopped);
    }

    void emptySessionLeavesNoFolder()
    {
        const ai::SessionStore store;
        QVERIFY(store.save(sampleState(), "file-a"));
        ai::SessionState empty;
        empty.chats = {ai::Chat()};
        QVERIFY(store.save(empty, "file-a"));
        QVERIFY(!QFileInfo::exists(aiSessions() + "/file-a"));
    }

    void checkpointsShareSnapshotsAndAreLimited()
    {
        ai::SessionState state;
        for (int i = 0; i < 5; ++i) {
            ai::Checkpoint checkpoint;
            checkpoint.before = QStringLiteral("v%1").arg(i);
            checkpoint.after = QStringLiteral("v%1").arg(i + 1);
            state.checkpoints.append(checkpoint);
        }
        const ai::SessionStore store(aiSessions(), 3);
        QVERIFY(store.save(state, "file-a"));
        const QDir snapshots(aiSessions() + "/file-a/snapshots");
        QCOMPARE(snapshots.entryList(QDir::Files).size(), 4);

        QFile::remove(snapshots.filePath(identity::digest("v5") + ".qz"));
        QVERIFY(store.load("file-a", &state));
        QCOMPARE(state.checkpoints.size(), 2); // the one without its text is gone
        QCOMPARE(state.checkpoints[0].before, QStringLiteral("v2"));
    }

    void imagesSurviveUntilTheirMessageIsSaved()
    {
        const ai::SessionStore store;
        const ai::Attachment photo = image();
        QVERIFY(store.saveImages({photo}, "file-a"));
        QVERIFY(ai::SessionStore().save(sampleState(), "file-a"));
        QCOMPARE(store.imageData(photo, "file-a"), photo.imageData);

        ai::SessionState state = sampleState();
        state.attachments = {photo};
        state.chats[0].transcript[0].attachmentIds = {photo.id};
        QVERIFY(store.save(state, "file-a"));
        ai::Attachment stored = photo;
        stored.imageData.clear();
        QCOMPARE(store.imageData(stored, "file-a"), photo.imageData);
        QVERIFY(store.save(sampleState(), "file-a"));
        QVERIFY(store.imageData(stored, "file-a").isEmpty());
    }

    void migrationMergesAndMovesImages()
    {
        const ai::SessionStore store;
        ai::SessionState source = sampleState("Untitled work");
        const ai::Attachment photo = image();
        source.attachments = {photo};
        source.chats[0].transcript[0].attachmentIds = {photo.id};
        QVERIFY(store.saveImages({photo}, "untitled-1"));
        QVERIFY(store.save(source, "untitled-1"));
        QVERIFY(store.save(sampleState("Existing"), "file-a"));

        ai::SessionState merged;
        QVERIFY(store.migrate("untitled-1", "file-a", &merged));
        QCOMPARE(merged.chats.size(), 2);
        QCOMPARE(merged.checkpoints.size(), 2);
        ai::Attachment stored = photo;
        stored.imageData.clear();
        QCOMPARE(store.imageData(stored, "file-a"), photo.imageData);
        QCOMPARE(store.identities(), QStringList{"file-a"});
    }

    void adoptsASessionStoredUnderAnotherKey()
    {
        touchFile(path("a.md"));
        const ai::SessionStore store;
        QVERIFY(store.save(sampleState(), "file-old"));
        store.touch("file-old", path("a.md"));
        ai::SessionState state;
        QVERIFY(store.loadAdoptingOrphans(key("a.md"), path("a.md"), &state));
        QCOMPARE(state.chats.size(), 1);
        QCOMPARE(store.identities(), QStringList{key("a.md")});
    }

    void clearingChatsKeepsRestorePoints()
    {
        const ai::SessionStore store;
        QVERIFY(store.save(sampleState(), "file-a"));
        ai::SessionState chatsOnly = sampleState();
        chatsOnly.checkpoints.clear();
        QVERIFY(store.save(chatsOnly, "file-b"));
        QVERIFY(store.clearAllChats());
        QCOMPARE(store.identities(), QStringList{"file-a"});
        ai::SessionState state;
        QVERIFY(store.load("file-a", &state));
        QVERIFY(state.chats.isEmpty());
        QCOMPARE(state.checkpoints.size(), 1);
        QVERIFY(store.clearAll());
        QVERIFY(store.identities().isEmpty());
    }

    void recoveryDrafts()
    {
        const RecoveryStore store;
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QUuid older = QUuid::createUuid(), newer = QUuid::createUuid();
        QVERIFY(store.save({older, {}, "Untitled", "old", now.addSecs(-60)}));
        QVERIFY(store.save({newer, {}, "Untitled", "new", now}));
        QCOMPARE(store.untitledDrafts().size(), 2);
        QCOMPARE(store.untitledDrafts().first().markdown, QStringLiteral("new"));

        touchFile(path("a.md"));
        QVERIFY(store.save({newer, path("a.md"), "a.md", "edited", now.addSecs(60)}));
        QCOMPARE(store.draft(path("a.md"), newer)->markdown, QStringLiteral("edited"));
        QVERIFY(store.save({newer, path("a.md"), "a.md", "stale", now.addSecs(-60)}));
        QVERIFY(!store.draft(path("a.md"), newer));
        QVERIFY(!QFileInfo::exists(store.draftPath(path("a.md"), newer)));
    }

    void documentSettingsFollowARename()
    {
        const MetadataStore store;
        QVERIFY(store.save({{"font", "Serif"}}, path("a.md")));
        QVERIFY(store.migrate(path("a.md"), path("b.md")));
        QVERIFY(store.metadata(path("a.md")).isEmpty());
        QCOMPARE(store.metadata(path("b.md"))["font"].toString(), QStringLiteral("Serif"));
        QCOMPARE(store.prune({}, false, {}), 0);
        QCOMPARE(store.prune({}, true, {path("b.md")}), 0);
        QCOMPARE(store.prune({}, true, {}), 1);
    }

    void usageIsGroupedByKind()
    {
        const ai::SessionStore store;
        QVERIFY(store.save(sampleState(), "file-a"));
        QVERIFY(RecoveryStore().save(
            {QUuid::createUuid(), {}, "Untitled", "x", QDateTime::currentDateTimeUtc()}));
        const Usage usage = measureUsage();
        QCOMPARE(usage.documentCount, 1);
        QCOMPARE(usage.categories.size(), 7);
        QVERIFY(usage.categories[0].bytes > 0); // chats
        QVERIFY(usage.categories[1].bytes > 0); // restore points
        QVERIFY(usage.categories[3].bytes > 0); // recovery
        QCOMPARE(usage.categories[6].bytes, 0);
    }

    void maintenanceRemovesOnlyUnreachableData()
    {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const ai::SessionStore store;
        touchFile(path("docs/kept.md"));
        const QUuid recoverable = QUuid::createUuid(), abandoned = QUuid::createUuid(),
                    live = QUuid::createUuid();
        for (const QUuid &id : {recoverable, abandoned, live})
            QVERIFY(store.save(sampleState(), identity::key({}, id)));
        const auto saved = [&](const QString &name, const QDateTime &used) {
            QVERIFY(store.save(sampleState(), key(name)));
            store.touch(key(name), path(name), used);
        };
        saved("docs/kept.md", now);
        saved("docs/deleted.md", now);
        saved("docs/old.md", now.addDays(-90));
        saved("unmounted/a.md", now);
        QVERIFY(store.save(sampleState(), "file-unknown")); // no record: left alone
        const RecoveryStore drafts;
        QVERIFY(drafts.save({recoverable, {}, "Untitled", "a", now}));
        QVERIFY(drafts.save({QUuid::createUuid(), {}, "Untitled", "![b](" + mediaStaging() + "/drafted/b.png)", now.addSecs(-60)}));
        QVERIFY(QDir().mkpath(mediaStaging() + "/one"));
        QVERIFY(QDir().mkpath(mediaStaging() + "/two"));
        QVERIFY(QDir().mkpath(mediaStaging() + "/drafted"));

        MaintenanceContext context;
        context.liveIdentities = {identity::key({}, live)};
        context.liveStagingDirectories = {mediaStaging() + "/one"};
        MaintenanceResult result = runMaintenance(context);
        QCOMPARE(result.removedSessions, 1);
        QCOMPARE(result.removedDrafts, 0); // both can still be recovered
        QCOMPARE(result.removedStagingDirectories, 1);
        QVERIFY(QFileInfo::exists(mediaStaging() + "/drafted")); // the draft shows it
        QVERIFY(!result.hadFailures);

        context.deletesDataForMissingFiles = true;
        QVERIFY(QFile::remove(path("docs/kept.md")) && QDir().mkpath(path("docs")));
        touchFile(path("docs/kept.md"));
        touchFile(path("docs/old.md"));
        QCOMPARE(runMaintenance(context).removedSessions, 1); // deleted.md

        context.retentionCutoff = now.addDays(-30);
        QCOMPARE(runMaintenance(context).removedSessions, 1); // old.md
        QCOMPARE(store.identities().size(), 5);
        QVERIFY(!runMaintenance(context).removedAnything());
    }

    void expiredDraftDoesNotProtectItsSession()
    {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QUuid id = QUuid::createUuid();
        QVERIFY(ai::SessionStore().save(sampleState(), identity::key({}, id)));
        QVERIFY(RecoveryStore().save({id, {}, "Untitled", "a", now.addDays(-40)}));
        MaintenanceContext context;
        context.retentionCutoff = now.addDays(-30);
        const MaintenanceResult result = runMaintenance(context);
        QCOMPARE(result.removedSessions, 1);
        QCOMPARE(result.removedDrafts, 1);
    }
};

QTEST_GUILESS_MAIN(StorageTest)
#include "StorageTest.moc"
