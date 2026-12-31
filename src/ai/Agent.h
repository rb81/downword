#pragma once

#include "ChatClient.h"
#include "DocumentTools.h"

#include <QObject>

namespace ai {

// What the assistant is shown of the document when a turn starts.
struct InitialContext
{
    enum Kind { Selection, CursorArea, EmptyDocument };
    Kind kind = EmptyDocument;
    QString text;
    qsizetype totalCharacters = 0;
    bool truncated = false;

    QString summary() const; // for the user
};

struct AgentRequest
{
    QString request;
    InitialContext context;
    QString markdown;
    Configuration configuration;
    QString apiKey;
    int contextWindow = 16'384;
    int maxCompletionTokens = kDefaultMaxCompletionTokens;
    QList<Attachment> attachments = {};    // sent with this message
    QList<Attachment> attachmentPool = {}; // readable through the tools
    QList<ChatMessage> history = {};       // earlier turns, prose only
    std::optional<AgentState> resume = {};
};

struct AgentResult
{
    QString markdown;
    QString summary;
    int rounds = 0;
    std::optional<TokenUsage> usage;
    QString contextSummary; // set when the conversation was compacted
};

struct AgentError
{
    enum Kind { Request, RoundLimit, EditsRejected };
    Kind kind = Request;
    QString message;
    int completedRounds = 0;
    int maximumRounds = 0;
};

// Runs one turn: asks the model, runs the tools it calls against an isolated
// draft, and repeats until it answers without calling any.
class Agent : public QObject
{
    Q_OBJECT
public:
    // The client must outlive the agent and not be shared while it runs.
    explicit Agent(ChatClient *client, QObject *parent = nullptr);

    bool running() const { return m_running; }
    void start(const AgentRequest &request);
    void cancel(); // silent

    static QList<ChatMessage> initialMessages(const AgentRequest &request);
    static ChatMessage compactedContinuation(const QString &request,
                                             const QList<Attachment> &attachments,
                                             bool hasAttachmentPool);

signals:
    void activity(const QString &description);
    void contentReceived(const QString &text);
    // The draft around one round's edits, once they were all applied.
    void edited(const QString &before, const QString &after);
    // Before the first round and after every complete one.
    void progressed(const ai::AgentState &state);
    void finished(const ai::AgentResult &result);
    void failed(const ai::AgentError &error);

private:
    void nextRound();
    void received(const Completion &completion);
    void compact(const Completion &completion, const ToolCall &call);
    void runTools(const Completion &completion);
    void completeRound();
    AgentState state() const;
    void fail(const AgentError &error);

    ChatClient *m_client;
    bool m_running = false;
    int m_generation = 0;
    AgentRequest m_request;
    std::unique_ptr<DocumentToolExecutor> m_tools;
    QList<ChatMessage> m_messages;
    int m_round = 0; // completed rounds
    int m_maximumRounds = 0;
    int m_estimatedPrompt = 0;
    int m_failedEditRounds = 0;
    Rejection m_failure;
    QString m_contextSummary;
    std::optional<TokenUsage> m_usage;
};

} // namespace ai
