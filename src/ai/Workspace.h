#pragma once

#include "Agent.h"
#include "Settings.h"

#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <functional>

class DocumentTab;

namespace ai {

// The assistant of one open document: its chats, the turn being worked on,
// and the versions it can go back to. History follows the document when it is
// saved, renamed or moved.
class Workspace : public QObject
{
    Q_OBJECT
public:
    // Reports whether the message went out. A refused one has a reason,
    // unless it was overtaken by something the user did meanwhile.
    using Sent = std::function<void(bool sent, const QString &error)>;

    // A null client creates a private one.
    Workspace(Settings *settings, DocumentTab *document, ChatClient *client = nullptr,
              const SessionStore &store = SessionStore(), QObject *parent = nullptr);
    ~Workspace() override;

    Settings *settings() const { return m_settings; }
    DocumentTab *document() const;

    // Follows the document to the file it is in now. Runs by itself when the
    // document's title changes.
    void bind();
    QString identity() const { return m_identity; }
    // An untitled document that is closed leaves nothing behind.
    void discardUntitledSession();

    const QList<Chat> &chats() const { return m_state.chats; }
    QList<const Chat *> chatsByDate() const; // newest first
    const Chat *currentChat() const;
    QUuid currentChatId() const { return m_chatId; }
    QString currentTitle() const;
    QList<Message> messages() const;
    std::optional<TokenUsage> usage() const;
    const QList<Checkpoint> &checkpoints() const { return m_state.checkpoints; }
    const Checkpoint *checkpoint(const QUuid &id) const;

    QList<Attachment> attachments(const QList<QUuid> &ids) const;
    QList<Attachment> reusableAttachments() const; // from this document's other chats
    QByteArray imageData(const Attachment &attachment) const;

    bool isWorking() const { return m_working || m_preparing; }
    QString systemError() const { return m_systemError; }
    void dismissSystemError();

    Configuration effectiveConfiguration() const;
    // For the current chat alone; the default profile stays as it is.
    void selectConfiguration(const QString &configurationId, const QString &model);

    void send(const QString &request, const QList<QUuid> &existingAttachments,
              const QList<Attachment> &newAttachments, Sent done);
    void stop();
    bool canRetry() const;
    bool canContinueAfterRoundLimit() const;
    // Picks up after the last complete round, with this many more allowed.
    void retry(int additionalRounds = 0);

    void newChat();
    void switchChat(const QUuid &id);
    void renameChat(const QUuid &id, const QString &title);
    void deleteChat(const QUuid &id);
    bool removeAttachment(const QUuid &messageId, const QUuid &attachmentId);

    // To the result of a version, or with a null id to the document before
    // the first one. Versions after it are dropped.
    void restore(const QUuid &checkpointId);

    // The chats and restore points of this document.
    bool clearHistory();
    // For every document. False with systemError() set when it failed.
    bool clearAllHistory(bool includingCheckpoints);
    // After another workspace cleared the shared history.
    void forgetClearedHistory(bool includingCheckpoints);

    void flush(); // writes what is still queued

    static QList<ChatMessage> buildHistory(const QList<Message> &messages, const QString &summary,
                                           int summarizedCount, const QList<Attachment> &attachments = {});

signals:
    void changed();
    // Text or activity was added to the reply being written.
    void messageChanged(const QUuid &id);
    void workingChanged();

private:
    struct Turn
    {
        QUuid chatId;
        QUuid messageId;
        QUuid checkpointId;
        QString request;
        QString baseline;
        Configuration configuration;
    };

    Chat *chat(const QUuid &id);
    Chat &ensureChat();
    Message *activeMessage();
    void sendPrepared(const QString &request, const QList<QUuid> &existing,
                      const QList<Attachment> &added, const Sent &done);
    void start(const AgentRequest &request);
    void finishTurn();
    void setWorking(bool working);

    void turnEdited(const QString &markdown);
    void turnProgressed(const AgentState &state);
    void turnFinished(const AgentResult &result);
    void turnFailed(const AgentError &error);
    void failResume(const QString &reason);
    void correctDrift(const QString &draft);
    void recordCheckpoint(const QString &summary, const QString &after);
    void reconcileCheckpoints(const QString &markdown);
    void appendText(const QString &text);
    void flushText();
    void finishMessage(Message::Status status, const QString &failure = {});

    bool hydrate(QList<Attachment> *attachments, QString *error) const;
    QList<Attachment> referenced(const QSet<QUuid> &ids) const;
    int contextCharacters(const Configuration &configuration) const;

    void persist();
    void waitForWrites();
    bool cleared(bool succeeded, bool includingCheckpoints, const QString &error);
    void resetHistory(bool includingCheckpoints);
    void openLatestChat();
    void setSystemError(const QString &error);

    Settings *m_settings;
    QPointer<DocumentTab> m_document;
    ChatClient *m_client;
    Agent *m_agent;
    SessionStore m_store;
    QThreadPool m_writer; // one thread, so the newest state lands last
    std::shared_ptr<std::atomic<int>> m_generation = std::make_shared<std::atomic<int>>(0);
    bool m_unwritten = false;

    QString m_identity;
    QUuid m_documentId;
    QString m_filePath;
    SessionState m_state;
    QUuid m_chatId;
    QString m_systemError;

    bool m_working = false;
    bool m_preparing = false;
    int m_revision = 0; // grows whenever a pending request stops being wanted
    Turn m_turn;
    QString m_pendingText;
    QTimer m_textTimer;
};

} // namespace ai
