#include "ChatClient.h"

#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QtMath>

namespace ai {

namespace {

constexpr int kMaxRetries = 2;
constexpr double kMaxRetryWait = 20;
constexpr int kTimeoutMs = 120000;

double retryAfterHeader(const QNetworkReply *reply)
{
    const QByteArray value = reply->rawHeader("Retry-After");
    if (value.isEmpty())
        return -1;
    bool ok = false;
    const double seconds = value.toDouble(&ok);
    if (ok)
        return qMax(0.0, seconds);
    const QDateTime date = QDateTime::fromString(QString::fromLatin1(value), Qt::RFC2822Date);
    return date.isValid() ? qMax<double>(0, QDateTime::currentDateTimeUtc().secsTo(date)) : -1;
}

} // namespace

ChatClient::ChatClient(QObject *parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)), m_retryTimer(new QTimer(this))
{
    m_retryTimer->setSingleShot(true);
    connect(m_retryTimer, &QTimer::timeout, this, &ChatClient::post);
}

ChatClient::~ChatClient()
{
    cancel();
}

void ChatClient::send(const Configuration &cfg, const QString &apiKey,
                      const QList<ChatMessage> &messages, int maxCompletionTokens)
{
    start(cfg, apiKey, buildRequest(cfg, apiKey, messages, maxCompletionTokens), false);
}

void ChatClient::stream(const Configuration &cfg, const QString &apiKey,
                        const QList<ChatMessage> &messages, const QList<ToolDefinition> &tools,
                        int maxCompletionTokens)
{
    start(cfg, apiKey, buildRequest(cfg, apiKey, messages, maxCompletionTokens, tools, true), true);
}

void ChatClient::start(const Configuration &cfg, const QString &apiKey, const Request &request,
                       bool streaming)
{
    QString error;
    if (m_active)
        error = QStringLiteral("A request is already in progress.");
    else
        cfg.validate(apiKey, &error);
    if (!error.isEmpty()) {
        // Reported from the event loop, like every other outcome.
        QTimer::singleShot(0, this, [this, error] { emit failed(error); });
        return;
    }
    m_active = true;
    m_streaming = streaming;
    m_emittedContent = false;
    m_attempt = 0;
    m_kind = cfg.provider;
    m_request = request;
    post();
}

void ChatClient::post()
{
    QNetworkRequest request(m_request.url);
    for (const auto &header : m_request.headers)
        request.setRawHeader(header.first, header.second);
    request.setTransferTimeout(kTimeoutMs);
    // A redirect would send the API key and the document to another address.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);

    if (m_streaming)
        m_reader = std::make_unique<StreamReader>(m_kind);
    m_reply = m_nam->post(request, m_request.body);
    if (m_streaming)
        connect(m_reply, &QNetworkReply::readyRead, this, &ChatClient::readStream);
    connect(m_reply, &QNetworkReply::finished, this, &ChatClient::replyFinished);
}

void ChatClient::readStream()
{
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300)
        return; // read whole as an error body when the reply finishes
    const QString text = m_reader->feed(m_reply->readAll());
    if (!text.isEmpty()) {
        const StreamReader *reader = m_reader.get();
        m_emittedContent = true;
        emit contentReceived(text);
        if (m_reader.get() != reader)
            return; // a receiver cancelled the request
    }
    if (m_reader->failed())
        failOrRetry(m_reader->error(), true);
    else if (m_reader->isDone())
        finishWith(m_reader->completion());
}

void ChatClient::replyFinished()
{
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = status >= 200 && status < 300;
    if (status == 0 || (ok && m_reply->error() != QNetworkReply::NoError)) {
        failOrRetry(QStringLiteral("Could not reach the provider: %1").arg(m_reply->errorString()),
                    true);
        return;
    }
    if (!ok) {
        const QByteArray body = m_reply->read(1024 * 1024);
        double wait = retryAfterHeader(m_reply);
        if (wait < 0)
            wait = parseErrorBody(body).retryAfter;
        QString error = status < 400
            ? QStringLiteral("The endpoint redirected the request. Check the endpoint address.")
            : parseResponse(m_kind, status, body).error;
        if (status == 429 && wait >= 0)
            error += QStringLiteral(" Try again in %1 seconds.").arg(qCeil(wait));
        // Quota errors without a short suggested wait would only burn more quota.
        const bool transient = status == 500 || (status >= 502 && status <= 504);
        const bool retryable = wait >= 0 ? (transient || status == 429) && wait <= kMaxRetryWait
                                         : transient;
        failOrRetry(error, retryable, wait);
        return;
    }
    if (!m_streaming) {
        finishWith(parseResponse(m_kind, status, m_reply->readAll()));
        return;
    }
    const StreamReader *reader = m_reader.get();
    readStream();
    if (!m_reader || m_reader.get() != reader)
        return;
    const QString text = m_reader->finish();
    if (!text.isEmpty()) {
        m_emittedContent = true;
        emit contentReceived(text);
        if (m_reader.get() != reader)
            return;
    }
    if (m_reader->failed())
        failOrRetry(m_reader->error(), true);
    else
        finishWith(m_reader->completion());
}

void ChatClient::finishWith(const Completion &completion)
{
    if (!completion.error.isEmpty()) {
        fail(completion.error);
        return;
    }
    dropReply();
    m_active = false;
    const Completion result = completion;
    emit finished(result);
    emit completed(result.text);
}

void ChatClient::failOrRetry(const QString &error, bool retryable, double retryAfter)
{
    if (!retryable || m_emittedContent || m_attempt >= kMaxRetries) {
        fail(error);
        return;
    }
    dropReply();
    const double wait = retryAfter >= 0 ? retryAfter : 0.5 * (1 << m_attempt);
    ++m_attempt;
    m_retryTimer->start(int(wait * 1000));
}

void ChatClient::fail(const QString &error)
{
    dropReply();
    m_active = false;
    emit failed(error);
}

void ChatClient::dropReply()
{
    m_reader.reset();
    if (!m_reply)
        return;
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}

void ChatClient::cancel()
{
    m_retryTimer->stop();
    dropReply();
    m_active = false;
}

} // namespace ai
