#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QUrl>

// AI provider catalog and wire formats. Every provider is translated to and
// from one shared message shape, so the rest of the app never sees a
// provider's own format.
namespace ai {

enum class ProviderKind { OpenAI, OpenAICompatible, OpenRouter, Ollama, Gemini, Anthropic };

struct ProviderInfo
{
    ProviderKind kind;
    QString id; // stable settings id ("openai", "anthropic", ...)
    QString displayName;
    QString defaultEndpoint;
    QString defaultModel;
    bool requiresAPIKey;
};

QList<ProviderInfo> providers();
const ProviderInfo &providerInfo(ProviderKind kind);
ProviderKind providerKindFromId(const QString &id, bool *ok = nullptr);

// One named connection. Empty endpoint / model mean "use the provider
// default", so default changes are picked up without touching stored values.
struct Configuration
{
    static constexpr int kDefaultMaxToolCallRounds = 20;

    QString id; // secret-store account and settings key (a QUuid string)
    QString name;
    ProviderKind provider = ProviderKind::OpenAI;
    QString endpoint;
    QString model;
    bool allowInsecureHTTP = false;
    QString anthropicWorkspaceID;
    int maxToolCallRounds = kDefaultMaxToolCallRounds;

    static Configuration preset(ProviderKind provider, const QString &name = QString());

    QString displayName() const;
    QString resolvedEndpoint() const;
    QString resolvedModel() const;
    int resolvedMaxToolCallRounds() const { return qBound(1, maxToolCallRounds, 50); }

    bool isLocalEndpoint() const;
    // True for a remote plain-http endpoint the user may choose to allow.
    bool requiresInsecureHTTPAcknowledgement() const;

    // Drops values that only restate the provider default.
    Configuration normalized() const;

    // The URL requests go to. Empty, with *error set, when the endpoint is
    // malformed or would send data over plain HTTP without permission.
    QUrl validatedEndpoint(QString *error = nullptr) const;
    QUrl modelListURL(QString *error = nullptr) const;

    enum class Problem { None, Endpoint, WorkspaceID, MissingKey, MissingModel };
    // MissingModel is checked last: it means everything else is ready.
    Problem validate(const QString &apiKey, QString *error = nullptr) const;

    bool operator==(const Configuration &other) const = default;
};

struct ToolCall
{
    QString id;
    QString name;
    QString arguments; // JSON text, as the model wrote it

    bool operator==(const ToolCall &other) const = default;
};

struct ContentPart
{
    enum Kind { Text, Image };
    Kind kind = Text;
    QString text;
    QString attachmentId;
    QString mediaType;
    int width = 0;
    int height = 0;
    QByteArray imageData; // present only in a live request, never persisted

    bool operator==(const ContentPart &other) const = default;
};

struct ChatMessage
{
    QString role; // "system" | "user" | "assistant" | "tool"
    QString content;
    QList<ContentPart> parts = {};
    QList<ToolCall> toolCalls = {};
    QString toolCallId = {};
    QJsonArray providerItems = {}; // replayed verbatim to the provider that sent them

    bool operator==(const ChatMessage &other) const = default;
};

QJsonObject messageToJson(const ChatMessage &message);
ChatMessage messageFromJson(const QJsonObject &object);

struct ToolDefinition
{
    QString name;
    QString description;
    QJsonObject parameters; // JSON Schema
};

// A prepared HTTP request.
struct Request
{
    QUrl url;
    QList<QPair<QByteArray, QByteArray>> headers;
    QByteArray body;
};

constexpr int kDefaultMaxCompletionTokens = 4096;

Request buildRequest(const Configuration &cfg, const QString &apiKey,
                     const QList<ChatMessage> &messages,
                     int maxCompletionTokens = kDefaultMaxCompletionTokens,
                     const QList<ToolDefinition> &tools = {}, bool stream = false);

// The authentication and identity headers alone, for model-list requests.
QList<QPair<QByteArray, QByteArray>> requestHeaders(const Configuration &cfg,
                                                    const QString &apiKey);

struct Usage
{
    int promptTokens = -1; // -1: not reported
    int completionTokens = -1;
    int totalTokens = -1;
};

struct Completion
{
    QString text;
    QString error; // non-empty when the response carries an error
    QList<ToolCall> toolCalls = {};
    QString finishReason = {};
    Usage usage = {};
    QJsonArray providerItems = {};
};

// Reads a non-streaming response body.
Completion parseResponse(ProviderKind kind, int httpStatus, const QByteArray &body);

// The readable part of an error body (OpenAI, Google and Ollama shapes, or a
// short raw excerpt), and the wait the provider suggested in seconds (-1: none).
struct ErrorDetails
{
    QString message;
    double retryAfter = -1;
};
ErrorDetails parseErrorBody(const QByteArray &body);

// Splits a server-sent event stream into its data payloads.
class SSEDecoder
{
public:
    static constexpr int kMaxEventBytes = 4 * 1024 * 1024;

    QList<QByteArray> feed(const QByteArray &data);
    QList<QByteArray> finish();
    QString error() const { return m_error; }

private:
    void processLine(QByteArray line, QList<QByteArray> &events);
    void emitEvent(QList<QByteArray> &events);

    QByteArray m_buffer;
    QByteArray m_event;
    bool m_hasData = false;
    QString m_error;
};

// Reads one streamed completion in the provider's format and accumulates it.
class StreamReader
{
public:
    explicit StreamReader(ProviderKind kind) : m_kind(kind) {}

    // Returns the text that arrived. Check failed() after every call.
    QString feed(const QByteArray &data);
    QString finish();

    bool isDone() const { return m_done; } // the provider ended the stream
    bool failed() const { return !m_error.isEmpty(); }
    QString error() const { return m_error; }
    Completion completion() const;

private:
    struct PartialCall
    {
        QString id;
        QString name;
        QString arguments;
    };

    QString consume(const QList<QByteArray> &events);
    QString consumeChat(const QJsonObject &event);
    QString consumeResponses(const QJsonObject &event);
    QString consumeAnthropic(const QJsonObject &event);
    QString consumeGemini(const QJsonObject &event);
    void addCall(int index, const QString &id, const QString &name, const QString &arguments);
    void mergeUsage(const Usage &usage);
    QJsonObject &geminiStep(int index, const char *type);
    void commitGeminiText(int index);
    QJsonArray geminiSteps() const;

    ProviderKind m_kind;
    SSEDecoder m_sse;
    qint64 m_bytes = 0;
    bool m_done = false;
    QString m_error;
    QString m_text;
    QMap<int, PartialCall> m_calls;
    QString m_finishReason;
    Usage m_usage;
    QJsonArray m_providerItems;
    // Gemini steps are rebuilt so they can be replayed with their signatures.
    QMap<int, QJsonObject> m_steps;
    QMap<int, QString> m_stepText;
    QMap<int, QString> m_stepArguments;
    QList<int> m_argumentsFromStart;
};

// Settings persistence. Keys are never part of this: they live in the Secret
// Service under the configuration id.
QJsonObject configurationToJson(const Configuration &cfg);
Configuration configurationFromJson(const QJsonObject &object);

} // namespace ai
