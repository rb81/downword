#pragma once

#include "Provider.h"
#include "storage/Storage.h"

#include <QDateTime>
#include <QUuid>

#include <memory>
#include <optional>

// The assistant's saved state for one document: chats, attachments and the
// versions it can restore.
namespace ai {

struct MessagePart
{
    enum Kind { Prose, Context, Tool };
    Kind kind = Prose;
    QString text;
};

struct ChangeSummary
{
    int insertions = 0;
    int deletions = 0;
    QUuid checkpointId; // null when the change restored an earlier version
};

struct RoundLimit
{
    int completed = 0;
    int maximum = 0;
};

struct Message
{
    enum Role { User, Assistant };
    enum Status { Complete, Streaming, Stopped, Failed };

    QUuid id = QUuid::createUuid();
    Role role = User;
    QList<MessagePart> parts = {};
    Status status = Complete;
    QString failure = {};
    std::optional<ChangeSummary> change = {};
    std::optional<RoundLimit> roundLimit = {};
    QList<QUuid> attachmentIds = {};
    QDateTime createdAt = QDateTime::currentDateTimeUtc();

    static Message user(const QString &text, const QList<QUuid> &attachmentIds = {});

    QString text() const; // the prose alone
    bool hasVisibleText() const { return !text().trimmed().isEmpty(); }
    bool isRestoration() const
    {
        return role == Assistant && change && change->checkpointId.isNull();
    }
    void appendProse(const QString &text);
    void appendActivity(const QString &text) { parts.append({MessagePart::Tool, text}); }
    void setFallbackProse(const QString &text);
    void trimProse();
};

struct Attachment
{
    enum Format { PlainText, Markdown, PDF, DOCX, Image };

    QUuid id = QUuid::createUuid();
    QString filename;
    Format format = PlainText;
    QString text;
    qint64 sourceByteCount = 0;
    QDateTime createdAt = QDateTime::currentDateTimeUtc();
    // Images only.
    QString mediaType;
    int width = 0;
    int height = 0;
    QString assetExtension;
    // Present between import and saving, and while a request is prepared.
    QByteArray imageData;

    bool isImage() const { return format == Image; }
    QString formatId() const;
    QString formatName() const;
    int estimatedTokens() const;
};

// The user's text followed by the attached sources, and images as parts.
ChatMessage userChatMessage(const QString &text, const QList<Attachment> &attachments);

struct Checkpoint
{
    QUuid id = QUuid::createUuid();
    QDateTime createdAt = QDateTime::currentDateTimeUtc();
    QString request;
    QString summary;
    QString before;
    QString after;
    ProviderKind provider = ProviderKind::OpenAI;
    QString model;
    bool available = true;
};

struct TokenUsage
{
    int promptTokens = 0;
    int completionTokens = -1;
    bool estimated = false;
    int total() const { return promptTokens + qMax(0, completionTokens); }
};

// Where an interrupted turn can pick up: always after a complete round.
struct AgentState
{
    QList<ChatMessage> messages;
    QString draft;
    int completedRounds = 0;
    QString contextSummary;
    int maximumRounds = 0; // 0: use the configuration's limit
};

struct ResumeState
{
    QString request;
    AgentState agent;
    QString baseline;
    Configuration configuration;
    QList<MessagePart> assistantParts;
    QUuid checkpointId;
};

struct Chat
{
    QUuid id = QUuid::createUuid();
    QString title;
    QDateTime createdAt = QDateTime::currentDateTimeUtc();
    QDateTime updatedAt = createdAt;
    bool isTitleCustom = false;
    QList<Message> transcript;
    // Replaces the first summarizedCount messages in what the model is sent.
    QString contextSummary;
    int summarizedCount = 0;
    // The chat's own model choice; empty follows the default profile.
    QString configurationId;
    QString model;
    std::optional<ResumeState> resume;
    std::optional<TokenUsage> usage;
};

struct SessionState
{
    QList<Chat> chats;
    QList<Checkpoint> checkpoints;
    QList<Attachment> attachments;

    bool isEmpty() const; // a chat without messages doesn't count
    void pruneAttachments();
};

// Reads and writes <root>/<identity>/. The index is written last, unchanged
// files are left alone, and each document version is stored once, compressed.
class SessionStore
{
public:
    explicit SessionStore(const QString &root = storage::aiSessions(), int checkpointLimit = 30);

    bool load(const QString &identity, SessionState *state, QString *error = nullptr) const;
    // Also moves in a session recorded for the same file under another key.
    bool loadAdoptingOrphans(const QString &identity, const QString &filePath,
                             SessionState *state, QString *error = nullptr) const;
    bool save(const SessionState &state, const QString &identity, QString *error = nullptr) const;
    // Merges one document's history into another's, then drops the source.
    bool migrate(const QString &from, const QString &to, SessionState *state,
                 QString *error = nullptr) const;

    void touch(const QString &identity, const QString &filePath,
               const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
    std::optional<storage::IdentityRecord> identityRecord(const QString &identity) const;
    QStringList identities() const;

    bool saveImages(const QList<Attachment> &attachments, const QString &identity,
                    QString *error = nullptr) const;
    QByteArray imageData(const Attachment &attachment, const QString &identity) const;

    bool clear(const QString &identity, QString *error = nullptr) const;
    bool clearAllChats(QString *error = nullptr) const; // keeps restore points
    bool clearAll(QString *error = nullptr) const;

private:
    QString folder(const QString &identity) const;
    QString assetFolder(const QString &identity) const;
    QString assetPath(const Attachment &attachment, const QString &identity) const;
    bool write(const QString &path, const QByteArray &data, QString *error) const;

    QString m_root;
    int m_checkpointLimit;
    std::shared_ptr<QHash<QString, QByteArray>> m_written;
};

} // namespace ai
