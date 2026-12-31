#pragma once

#include "Provider.h"

#include <QObject>

#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace ai {

// One completion at a time over HTTP, whole or streamed. Failures that are
// worth repeating are retried twice, but never once text has been shown.
class ChatClient : public QObject
{
    Q_OBJECT
public:
    explicit ChatClient(QObject *parent = nullptr);
    ~ChatClient() override;

    bool busy() const { return m_active; }

    void send(const Configuration &cfg, const QString &apiKey,
              const QList<ChatMessage> &messages,
              int maxCompletionTokens = kDefaultMaxCompletionTokens);
    // Virtual so tests can script the model.
    virtual void stream(const Configuration &cfg, const QString &apiKey,
                        const QList<ChatMessage> &messages, const QList<ToolDefinition> &tools,
                        int maxCompletionTokens);
    // Ends the request without emitting anything.
    virtual void cancel();

signals:
    void contentReceived(const QString &text);
    void completed(const QString &text);
    // Emitted before completed(), with tool calls, usage and replay items.
    void finished(const ai::Completion &completion);
    void failed(const QString &error);

private:
    void start(const Configuration &cfg, const QString &apiKey, const Request &request,
               bool streaming);
    void post();
    void readStream();
    void replyFinished();
    void finishWith(const Completion &completion);
    void failOrRetry(const QString &error, bool retryable, double retryAfter = -1);
    void fail(const QString &error);
    void dropReply();

    QNetworkAccessManager *m_nam;
    QNetworkReply *m_reply = nullptr;
    QTimer *m_retryTimer;
    bool m_active = false;
    bool m_streaming = false;
    bool m_emittedContent = false;
    int m_attempt = 0;
    ProviderKind m_kind = ProviderKind::OpenAI;
    Request m_request;
    std::unique_ptr<StreamReader> m_reader;
};

} // namespace ai
