#include "ai/ChatClient.h"
#include "ai/Provider.h"
#include "ai/SecretStore.h"
#include "studio/StudioTheme.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusServer>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <unistd.h>

// Enough of org.freedesktop.portal.Secret for the portal-backed store: one
// master secret per app, handed out through the fd plus the Request Response
// signal.
class FakeSecretPortal : public QDBusVirtualObject
{
public:
    QByteArray master = QByteArray(32, 's');

    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override
    {
        if (message.member() != QLatin1String("RetrieveSecret")
            || message.signature() != QLatin1String("ha{sv}"))
            return false;
        const QString handle = QStringLiteral("/org/freedesktop/portal/desktop/request/fake/downword");
        connection.send(message.createReply({QVariant::fromValue(QDBusObjectPath(handle))}));
        // The message (and its fd) is destroyed when handleMessage returns,
        // so write the secret into the fd now; only the Response signal is
        // delayed, like the real portal (answer on the handle after the call).
        const int fd = message.arguments().at(0).value<QDBusUnixFileDescriptor>().fileDescriptor();
        ::write(fd, master.constData(), master.size());
        QTimer::singleShot(20, [connection, handle] {
            QDBusMessage signal = QDBusMessage::createSignal(
                handle, QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"));
            signal.setArguments({0u, QVariantMap{{QStringLiteral("token"), QStringLiteral("tok-1")}}});
            connection.send(signal);
        });
        return true;
    }
};

// Assistant gate (F2, this pass's scope): provider catalog vs the macOS
// adapter defaults, request wire shapes per provider, response parsing,
// the ephemeral secret store, the chat client end-to-end against a local
// mock HTTP server, the insecure-HTTP refusal, and the pane's chat flow.
class AssistantTest : public QObject
{
    Q_OBJECT

    // A minimal HTTP/1.1 server that captures one request and answers
    // with a canned response. Loopback only, so no sandbox network leave.
    class MockServer : public QTcpServer
    {
    public:
        QByteArray requestHead;
        QByteArray requestBody;
        QByteArray responseBody = "{}";
        int responseStatus = 200;
        QByteArray extraHeaders; // complete "Name: value\r\n" lines
        // Answers for successive requests; the fields above follow when empty.
        QList<QPair<int, QByteArray>> queue;
        int requestCount = 0;

        bool start()
        {
            return listen(QHostAddress::LocalHost, 0);
        }

        QString endpoint(const QString &path) const
        {
            return QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(path);
        }

    protected:
        void incomingConnection(qintptr socketDescriptor) override
        {
            auto *socket = new QTcpSocket(this);
            socket->setSocketDescriptor(socketDescriptor);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                m_buffer += socket->readAll();
                const int headEnd = m_buffer.indexOf("\r\n\r\n");
                if (headEnd < 0)
                    return;
                requestHead = m_buffer.left(headEnd);
                int contentLength = 0;
                for (const QByteArray &line : requestHead.split('\n')) {
                    if (line.toLower().startsWith("content-length:"))
                        contentLength = line.mid(15).trimmed().toInt();
                }
                const QByteArray body = m_buffer.mid(headEnd + 4);
                if (body.size() < contentLength)
                    return;
                requestBody = body.left(contentLength);
                m_buffer.clear();
                ++requestCount;
                if (!queue.isEmpty()) {
                    const auto next = queue.takeFirst();
                    responseStatus = next.first;
                    responseBody = next.second;
                }
                const QByteArray reason = responseStatus == 200 ? "OK" : "Error";
                socket->write(QStringLiteral("HTTP/1.1 %1 %2\r\nContent-Type: application/json\r\n"
                                             "Content-Length: %3\r\nConnection: close\r\n%4\r\n")
                                  .arg(responseStatus)
                                  .arg(reason)
                                  .arg(responseBody.size())
                                  .arg(QString::fromLatin1(extraHeaders))
                                  .toUtf8()
                              + responseBody);
                socket->flush();
                socket->disconnectFromHost();
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }

    private:
        QByteArray m_buffer;
    };

    static ai::Configuration configFor(ai::ProviderKind kind, const QString &endpoint)
    {
        ai::Configuration cfg;
        cfg.id = QStringLiteral("test-config");
        cfg.provider = kind;
        cfg.endpoint = endpoint;
        cfg.model = QStringLiteral("test-model");
        return cfg;
    }

    static QJsonObject bodyOf(const ai::Request &request)
    {
        return QJsonDocument::fromJson(request.body).object();
    }

    static QString headerOf(const ai::Request &request, const QByteArray &name)
    {
        for (const auto &header : request.headers) {
            if (header.first.toLower() == name.toLower())
                return QString::fromUtf8(header.second);
        }
        return QString();
    }

    // Runs a client send against the mock server and returns the signal
    // payload ("ok:<text>" or "err:<error>").
    static QString sendAndWait(ai::ChatClient &client, const ai::Configuration &cfg,
                               const QString &key, MockServer &server)
    {
        QString result;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&client, &ai::ChatClient::completed, &loop,
                         [&](const QString &text) {
                             result = QStringLiteral("ok:") + text;
                             loop.quit();
                         });
        QObject::connect(&client, &ai::ChatClient::failed, &loop,
                         [&](const QString &error) {
                             result = QStringLiteral("err:") + error;
                             loop.quit();
                         });
        client.send(cfg, key, {{QStringLiteral("user"), QStringLiteral("hello")}});
        timeout.start(5000);
        loop.exec();
        return result;
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("downword-test"));
        QCoreApplication::setApplicationName(QStringLiteral("assistant-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_settingsDir.filePath(QStringLiteral("settings")));
    }

    void providerCatalogMatchesMacOS()
    {
        const QList<ai::ProviderInfo> all = ai::providers();
        QCOMPARE(all.size(), 6);
        QSet<QString> ids;
        for (const ai::ProviderInfo &info : all) {
            QVERIFY(!ids.contains(info.id));
            ids.insert(info.id);
            QVERIFY(!info.defaultEndpoint.isEmpty());
        }
        QCOMPARE(ai::providerInfo(ai::ProviderKind::OpenAI).defaultEndpoint,
                 QStringLiteral("https://api.openai.com/v1/responses"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::OpenRouter).defaultEndpoint,
                 QStringLiteral("https://openrouter.ai/api/v1/chat/completions"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::Ollama).defaultEndpoint,
                 QStringLiteral("http://localhost:11434/v1/chat/completions"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::Anthropic).defaultEndpoint,
                 QStringLiteral("https://api.anthropic.com/v1/messages"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::Gemini).defaultEndpoint,
                 QStringLiteral("https://generativelanguage.googleapis.com/v1beta/interactions"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::Anthropic).defaultModel,
                 QStringLiteral("claude-opus-4-7"));
        QCOMPARE(ai::providerInfo(ai::ProviderKind::Gemini).defaultModel,
                 QStringLiteral("gemini-3.8-flash"));
        QVERIFY(!ai::providerInfo(ai::ProviderKind::Ollama).requiresAPIKey);
        QVERIFY(ai::providerInfo(ai::ProviderKind::Anthropic).requiresAPIKey);

        bool ok = false;
        QCOMPARE(ai::providerKindFromId(QStringLiteral("anthropic"), &ok),
                 ai::ProviderKind::Anthropic);
        QVERIFY(ok);
        ai::providerKindFromId(QStringLiteral("nope"), &ok);
        QVERIFY(!ok);
    }

    void requestWireShapes()
    {
        const QList<ai::ChatMessage> messages{
            {QStringLiteral("system"), QStringLiteral("Be brief.")},
            {QStringLiteral("user"), QStringLiteral("hello")},
        };

        // OpenRouter: chat-completions shape + identity headers.
        {
            const ai::Request request = ai::buildRequest(
                configFor(ai::ProviderKind::OpenRouter,
                          QStringLiteral("https://openrouter.ai/api/v1/chat/completions")),
                QStringLiteral("sk-key"), messages);
            QCOMPARE(request.url.toString(),
                     QStringLiteral("https://openrouter.ai/api/v1/chat/completions"));
            QCOMPARE(headerOf(request, "Authorization"), QStringLiteral("Bearer sk-key"));
            QCOMPARE(headerOf(request, "X-Title"), QStringLiteral("Downword"));
            const QJsonObject body = bodyOf(request);
            QCOMPARE(body.value("model").toString(), QStringLiteral("test-model"));
            QCOMPARE(body.value("stream").toBool(), false);
            const QJsonArray msgs = body.value("messages").toArray();
            QCOMPARE(msgs.size(), 2);
            QCOMPARE(msgs.at(0).toObject().value("role").toString(), QStringLiteral("system"));
            QCOMPARE(msgs.at(1).toObject().value("content").toString(), QStringLiteral("hello"));
        }

        // Ollama: no Authorization header when the key is empty.
        {
            const ai::Request request = ai::buildRequest(
                configFor(ai::ProviderKind::Ollama,
                          QStringLiteral("http://localhost:11434/v1/chat/completions")),
                QString(), messages);
            QVERIFY(headerOf(request, "Authorization").isEmpty());
        }

        // OpenAI Responses: input items + max_output_tokens.
        {
            const ai::Request request = ai::buildRequest(
                configFor(ai::ProviderKind::OpenAI,
                          QStringLiteral("https://api.openai.com/v1/responses")),
                QStringLiteral("sk-key"), messages, 1234);
            QCOMPARE(headerOf(request, "Authorization"), QStringLiteral("Bearer sk-key"));
            const QJsonObject body = bodyOf(request);
            QCOMPARE(body.value("max_output_tokens").toInt(), 1234);
            const QJsonArray input = body.value("input").toArray();
            QCOMPARE(input.size(), 2);
            QCOMPARE(input.at(0).toObject().value("role").toString(), QStringLiteral("system"));
        }

        // Anthropic: x-api-key + version headers, system collapse, blocks.
        {
            const ai::Request request = ai::buildRequest(
                configFor(ai::ProviderKind::Anthropic,
                          QStringLiteral("https://api.anthropic.com/v1/messages")),
                QStringLiteral("sk-key"), messages, 256);
            QCOMPARE(headerOf(request, "x-api-key"), QStringLiteral("sk-key"));
            QCOMPARE(headerOf(request, "anthropic-version"), QStringLiteral("2023-06-01"));
            const QJsonObject body = bodyOf(request);
            QCOMPARE(body.value("max_tokens").toInt(), 256);
            QCOMPARE(body.value("system").toString(), QStringLiteral("Be brief."));
            const QJsonArray msgs = body.value("messages").toArray();
            QCOMPARE(msgs.size(), 1); // the system turn collapsed
            const QJsonArray content = msgs.at(0).toObject().value("content").toArray();
            QCOMPARE(content.at(0).toObject().value("type").toString(), QStringLiteral("text"));
            QCOMPARE(content.at(0).toObject().value("text").toString(), QStringLiteral("hello"));
        }

        // Gemini: x-goog-api-key, user_input items, system_instruction,
        // models/ prefix strip.
        {
            ai::Configuration cfg = configFor(
                ai::ProviderKind::Gemini,
                QStringLiteral("https://generativelanguage.googleapis.com/v1beta/interactions"));
            cfg.model = QStringLiteral("models/gemini-3.8-flash");
            const ai::Request request = ai::buildRequest(cfg, QStringLiteral("sk-key"), messages);
            QCOMPARE(headerOf(request, "x-goog-api-key"), QStringLiteral("sk-key"));
            const QJsonObject body = bodyOf(request);
            QCOMPARE(body.value("model").toString(), QStringLiteral("gemini-3.8-flash"));
            QCOMPARE(body.value("system_instruction").toString(), QStringLiteral("Be brief."));
            QCOMPARE(body.value("store").toBool(), false);
            const QJsonArray input = body.value("input").toArray();
            QCOMPARE(input.size(), 1);
            QCOMPARE(input.at(0).toObject().value("type").toString(),
                     QStringLiteral("user_input"));
        }
    }

    void responseParsing()
    {
        // Chat completions shape.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::OpenRouter, 200,
                R"({"choices":[{"message":{"role":"assistant","content":"hi there"}}]})");
            QVERIFY(completion.error.isEmpty());
            QCOMPARE(completion.text, QStringLiteral("hi there"));
        }
        // OpenAI Responses shape.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::OpenAI, 200,
                R"({"output":[{"type":"message","content":[{"type":"output_text","text":"answer"}]}]})");
            QVERIFY(completion.error.isEmpty());
            QCOMPARE(completion.text, QStringLiteral("answer"));
        }
        // Anthropic shape.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::Anthropic, 200,
                R"({"content":[{"type":"text","text":"claude says"}]})");
            QVERIFY(completion.error.isEmpty());
            QCOMPARE(completion.text, QStringLiteral("claude says"));
        }
        // Gemini steps shape.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::Gemini, 200,
                R"({"steps":[{"type":"model_output","content":[{"type":"text","text":"gem"}]}]})");
            QVERIFY(completion.error.isEmpty());
            QCOMPARE(completion.text, QStringLiteral("gem"));
        }
        // Error shapes: object message, Ollama's bare string, HTTP status.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::OpenRouter, 401,
                R"({"error":{"message":"bad key"}})");
            QCOMPARE(completion.error, QStringLiteral("The AI request failed (HTTP 401): bad key"));
        }
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::Ollama, 404, R"({"error":"model not found"})");
            QCOMPARE(completion.error,
                     QStringLiteral("The AI request failed (HTTP 404): model not found"));
        }
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::OpenAI, 500, "not json");
            QVERIFY(!completion.error.isEmpty());
        }
        // Empty reply.
        {
            const ai::Completion completion = ai::parseResponse(
                ai::ProviderKind::OpenRouter, 200, R"({"choices":[]})");
            QVERIFY(!completion.error.isEmpty());
        }
    }

    void ephemeralSecretStore()
    {
        ai::EphemeralSecretStore store;
        QVERIFY(store.apiKey(QStringLiteral("acct")).isEmpty());
        QVERIFY(store.setAPIKey(QStringLiteral("acct"), QStringLiteral("key-1")));
        QCOMPARE(store.apiKey(QStringLiteral("acct")), QStringLiteral("key-1"));
        QVERIFY(store.setAPIKey(QStringLiteral("acct"), QStringLiteral("key-2")));
        QCOMPARE(store.apiKey(QStringLiteral("acct")), QStringLiteral("key-2"));
        QVERIFY(store.setAPIKey(QStringLiteral("acct"), QString()));
        QVERIFY(store.apiKey(QStringLiteral("acct")).isEmpty());
    }

    void portalSecretStoreRoundTrip()
    {
        // A peer-to-peer D-Bus server stands in for the desktop portal.
        QThread thread;
        FakeSecretPortal portal;
        QDBusServer *server = nullptr;
        std::atomic<bool> connected{false};
        portal.moveToThread(&thread);
        thread.start();
        const auto cleanup = qScopeGuard([&] {
            QDBusConnection::disconnectFromPeer(QStringLiteral("portal-test"));
            QMetaObject::invokeMethod(&portal, [&] {
                delete server;
                portal.moveToThread(QCoreApplication::instance()->thread());
            }, Qt::BlockingQueuedConnection);
            thread.quit();
            thread.wait();
        });
        QMetaObject::invokeMethod(&portal, [&] {
            server = new QDBusServer(&portal);
            connect(server, &QDBusServer::newConnection, &portal,
                    [&](QDBusConnection connection) {
                        connected = connection.registerVirtualObject(QStringLiteral("/"), &portal,
                                                                      QDBusConnection::SubPath);
                    });
        }, Qt::BlockingQueuedConnection);

        {
            const QDBusConnection bus = QDBusConnection::connectToPeer(
                server->address(), QStringLiteral("portal-test"));
            QVERIFY(bus.isConnected());
            QTRY_VERIFY(connected.load());
            QTRY_VERIFY(bus.connectionCapabilities().testFlag(QDBusConnection::UnixFileDescriptorPassing));

            ai::PortalSecretStore store(bus);
            QVERIFY(store.apiKey(QStringLiteral("acct")).isEmpty());
            QCOMPARE(store.lastError(), QString());
            QVERIFY2(store.setAPIKey(QStringLiteral("acct"), QStringLiteral("key-1")),
                     qPrintable(store.lastError()));
            QCOMPARE(store.apiKey(QStringLiteral("acct")), QStringLiteral("key-1"));

            // Persisted encrypted, never plaintext.
            const QSettings settings;
            const QString blob = settings.value(QStringLiteral("ai/encryptedKeys")).toString();
            QVERIFY(!blob.isEmpty());
            QVERIFY(!blob.contains(QStringLiteral("key-1")));

            // A fresh store on the same bus reads the key back via the portal.
            ai::PortalSecretStore second(bus);
            QCOMPARE(second.apiKey(QStringLiteral("acct")), QStringLiteral("key-1"));

            QVERIFY(store.setAPIKey(QStringLiteral("acct"), QString()));
            QVERIFY(store.apiKey(QStringLiteral("acct")).isEmpty());
            ai::PortalSecretStore third(bus);
            QVERIFY(third.apiKey(QStringLiteral("acct")).isEmpty());
        }
    }

    void configurationJsonRoundTrip()
    {
        ai::Configuration cfg;
        cfg.id = QStringLiteral("id-1");
        cfg.name = QStringLiteral("Work");
        cfg.provider = ai::ProviderKind::Anthropic;
        cfg.endpoint = QStringLiteral("https://example.com/v1/messages");
        cfg.model = QStringLiteral("claude-test");
        cfg.allowInsecureHTTP = true;
        const ai::Configuration back = ai::configurationFromJson(ai::configurationToJson(cfg));
        QCOMPARE(back.id, cfg.id);
        QCOMPARE(back.name, cfg.name);
        QCOMPARE(back.provider, cfg.provider);
        QCOMPARE(back.endpoint, cfg.endpoint);
        QCOMPARE(back.model, cfg.model);
        QCOMPARE(back.allowInsecureHTTP, cfg.allowInsecureHTTP);
        QCOMPARE(back.resolvedEndpoint(), cfg.endpoint);
        QCOMPARE(back.displayName(), QStringLiteral("Work"));
    }

    void chatClientEndToEnd()
    {
        MockServer server;
        QVERIFY(server.start());
        server.responseBody = R"({"choices":[{"message":{"content":"mock reply"}}]})";

        ai::ChatClient client;
        const ai::Configuration cfg = configFor(
            ai::ProviderKind::OpenAICompatible, server.endpoint(QStringLiteral("/v1/chat/completions")));
        const QString result = sendAndWait(client, cfg, QStringLiteral("sk-test"), server);
        QCOMPARE(result, QStringLiteral("ok:mock reply"));

        // The mock captured a well-formed request with the key and body.
        QVERIFY(server.requestHead.contains("POST /v1/chat/completions"));
        QVERIFY(server.requestHead.toLower().contains("authorization: bearer sk-test"));
        const QJsonObject body = QJsonDocument::fromJson(server.requestBody).object();
        QCOMPARE(body.value("model").toString(), QStringLiteral("test-model"));
        QCOMPARE(body.value("messages").toArray().at(0).toObject().value("content").toString(),
                 QStringLiteral("hello"));
    }

    void chatClientSurfacesProviderErrors()
    {
        MockServer server;
        QVERIFY(server.start());
        server.responseStatus = 401;
        server.responseBody = R"({"error":{"message":"unauthorized"}})";

        ai::ChatClient client;
        const ai::Configuration cfg = configFor(
            ai::ProviderKind::OpenAICompatible, server.endpoint(QStringLiteral("/v1/chat/completions")));
        const QString result = sendAndWait(client, cfg, QStringLiteral("sk-bad"), server);
        QCOMPARE(result, QStringLiteral("err:The AI request failed (HTTP 401): unauthorized"));
        QCOMPARE(server.requestCount, 1); // a bad key is not worth repeating
    }

    void chatClientRefusesInsecureHTTP()
    {
        ai::ChatClient client;
        ai::Configuration cfg = configFor(ai::ProviderKind::OpenAICompatible,
                                          QStringLiteral("http://example.com/v1/chat/completions"));
        QString result;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&client, &ai::ChatClient::failed, &loop,
                         [&](const QString &error) {
                             result = error;
                             loop.quit();
                         });
        client.send(cfg, QStringLiteral("sk-test"),
                    {{QStringLiteral("user"), QStringLiteral("hello")}});
        timeout.start(5000);
        loop.exec();
        QVERIFY(result.contains(QStringLiteral("plain HTTP")));

        // Loopback http is allowed without the opt-in (local Ollama).
        MockServer server;
        QVERIFY(server.start());
        server.responseBody = R"({"choices":[{"message":{"content":"local"}}]})";
        ai::Configuration local = configFor(ai::ProviderKind::Ollama,
                                            server.endpoint(QStringLiteral("/v1/chat/completions")));
        ai::ChatClient client2;
        QCOMPARE(sendAndWait(client2, local, QString(), server), QStringLiteral("ok:local"));
    }

    void messageJsonNeverHoldsImageBytes()
    {
        ai::ChatMessage message{QStringLiteral("user"), QStringLiteral("look")};
        ai::ContentPart image;
        image.kind = ai::ContentPart::Image;
        image.attachmentId = QStringLiteral("a1");
        image.mediaType = QStringLiteral("image/jpeg");
        image.width = 4;
        image.height = 3;
        image.imageData = "JPEGBYTES";
        message.parts = {{ai::ContentPart::Text, QStringLiteral("look")}, image};
        message.toolCalls = {{QStringLiteral("c1"), QStringLiteral("read_lines"),
                              QStringLiteral("{\"start\":1}")}};
        const QJsonObject json = ai::messageToJson(message);
        const QByteArray text = QJsonDocument(json).toJson();
        QVERIFY(!text.contains("JPEGBYTES"));
        QVERIFY(!text.contains(QByteArray("JPEGBYTES").toBase64()));
        message.parts[1].imageData.clear();
        QCOMPARE(ai::messageFromJson(json), message);
    }

    void toolAndImageWireShapes()
    {
        ai::ContentPart image;
        image.kind = ai::ContentPart::Image;
        image.mediaType = QStringLiteral("image/png");
        image.imageData = "PNG";
        ai::ChatMessage user{QStringLiteral("user"), QStringLiteral("q")};
        user.parts = {{ai::ContentPart::Text, QStringLiteral("q")}, image};
        ai::ChatMessage assistant{QStringLiteral("assistant"), QString()};
        assistant.toolCalls = {{QStringLiteral("c1"), QStringLiteral("t"), QStringLiteral("{\"a\":1}")},
                               {QStringLiteral("c2"), QStringLiteral("t"), QStringLiteral("{}")}};
        ai::ChatMessage first{QStringLiteral("tool"), QStringLiteral("r1")};
        first.toolCallId = QStringLiteral("c1");
        ai::ChatMessage second{QStringLiteral("tool"), QStringLiteral("r2")};
        second.toolCallId = QStringLiteral("c2");
        const QList<ai::ChatMessage> messages{user, assistant, first, second};
        const QList<ai::ToolDefinition> tools{
            {QStringLiteral("t"), QStringLiteral("d"), QJsonObject{{"type", "object"}}}};
        const auto body = [&](ai::ProviderKind kind) {
            return bodyOf(ai::buildRequest(configFor(kind, QString()), QStringLiteral("k"), messages,
                                           100, tools, true));
        };

        const QJsonObject chat = body(ai::ProviderKind::OpenRouter);
        QCOMPARE(chat["stream"].toBool(), true);
        QCOMPARE(chat["tools"][0]["function"]["name"].toString(), QStringLiteral("t"));
        QCOMPARE(chat["messages"][0]["content"][1]["image_url"]["url"].toString(),
                 QStringLiteral("data:image/png;base64,UE5H"));
        QCOMPARE(chat["messages"][1]["tool_calls"][0]["function"]["arguments"].toString(),
                 QStringLiteral("{\"a\":1}"));
        QVERIFY(!chat["messages"][1].toObject().contains("content"));
        QCOMPARE(chat["messages"][3]["tool_call_id"].toString(), QStringLiteral("c2"));

        const QJsonObject responses = body(ai::ProviderKind::OpenAI);
        QCOMPARE(responses["tools"][0]["name"].toString(), QStringLiteral("t"));
        QCOMPARE(responses["input"][0]["content"][1]["type"].toString(), QStringLiteral("input_image"));
        QCOMPARE(responses["input"][1]["type"].toString(), QStringLiteral("function_call"));
        QCOMPARE(responses["input"][4]["call_id"].toString(), QStringLiteral("c2"));

        // Both results of the round share one user message.
        const QJsonObject anthropic = body(ai::ProviderKind::Anthropic);
        QCOMPARE(anthropic["messages"].toArray().size(), 3);
        QCOMPARE(anthropic["messages"][0]["content"][1]["source"]["data"].toString(),
                 QStringLiteral("UE5H"));
        QCOMPARE(anthropic["messages"][1]["content"][0]["input"]["a"].toInt(), 1);
        QCOMPARE(anthropic["messages"][2]["content"].toArray().size(), 2);
        QVERIFY(anthropic["tools"][0].toObject().contains("input_schema"));

        const QJsonObject gemini = body(ai::ProviderKind::Gemini);
        QCOMPARE(gemini["input"][0]["content"][1]["mime_type"].toString(), QStringLiteral("image/png"));
        QCOMPARE(gemini["input"][1]["arguments"]["a"].toInt(), 1);
        QCOMPARE(gemini["input"][3]["name"].toString(), QStringLiteral("t"));
        QCOMPARE(gemini["input"][3]["result"][0]["text"].toString(), QStringLiteral("r1"));
    }

    void endpointRules()
    {
        const auto list = [](ai::ProviderKind kind, const QString &endpoint = QString()) {
            return configFor(kind, endpoint).modelListURL().toString();
        };
        QCOMPARE(list(ai::ProviderKind::OpenAI), QStringLiteral("https://api.openai.com/v1/models"));
        QCOMPARE(list(ai::ProviderKind::OpenRouter), QStringLiteral("https://openrouter.ai/api/v1/models"));
        QCOMPARE(list(ai::ProviderKind::Ollama), QStringLiteral("http://localhost:11434/api/tags"));
        QCOMPARE(list(ai::ProviderKind::Gemini),
                 QStringLiteral("https://generativelanguage.googleapis.com/v1beta/models?pageSize=1000"));
        QCOMPARE(list(ai::ProviderKind::Anthropic),
                 QStringLiteral("https://api.anthropic.com/v1/models?limit=1000"));

        const auto compatible = [](const QString &endpoint) {
            return configFor(ai::ProviderKind::OpenAICompatible, endpoint);
        };
        const QString full = QStringLiteral("https://h.test/v1/chat/completions");
        for (const char *shortForm : {"https://h.test", "https://h.test/", "https://h.test/v1",
                                      "https://h.test/v1/"}) {
            QCOMPARE(compatible(QLatin1String(shortForm)).validatedEndpoint().toString(), full);
        }
        QVERIFY(compatible(QStringLiteral("not a url")).validatedEndpoint().isEmpty());

        // Only providers people host themselves may opt in to plain HTTP.
        ai::Configuration remote = compatible(QStringLiteral("http://h.test/v1"));
        QVERIFY(remote.requiresInsecureHTTPAcknowledgement());
        QVERIFY(remote.validatedEndpoint().isEmpty());
        remote.allowInsecureHTTP = true;
        QVERIFY(!remote.validatedEndpoint().isEmpty());
        remote.provider = ai::ProviderKind::Anthropic;
        QVERIFY(remote.validatedEndpoint().isEmpty());

        ai::Configuration missing = compatible(full);
        missing.model.clear();
        QCOMPARE(missing.validate(QString()), ai::Configuration::Problem::MissingKey);
        QCOMPARE(missing.validate(QStringLiteral("k")), ai::Configuration::Problem::MissingModel);
    }

    void errorBodies()
    {
        const ai::ErrorDetails google = ai::parseErrorBody(
            R"([{"error":{"message":"quota","details":[{"retryDelay":"1.5s"}]}}])");
        QCOMPARE(google.message, QStringLiteral("quota"));
        QCOMPARE(google.retryAfter, 1.5);
        QCOMPARE(ai::parseErrorBody("<h1>Bad\n gateway</h1>").message,
                 QStringLiteral("<h1>Bad gateway</h1>"));
        QCOMPARE(ai::parseErrorBody("[]").retryAfter, -1.0);
    }

    void streamReaders_data()
    {
        QTest::addColumn<ai::ProviderKind>("kind");
        QTest::addColumn<QByteArray>("stream");
        QTest::addColumn<int>("tokens");

        QTest::newRow("chat completions") << ai::ProviderKind::OpenRouter << QByteArray(
            ": keep-alive\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hé\"}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"llo\"}}]}\r\n\r\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c1\",\"function\":{\"name\":\"t\",\"arguments\":\"{\\\"a\\\":\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"1}\"}}]},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":5,\"completion_tokens\":2}}\n\n"
            "data: [DONE]\n\n") << 7;
        QTest::newRow("responses") << ai::ProviderKind::OpenAI << QByteArray(
            "data: {\"type\":\"response.output_text.delta\",\"delta\":\"Hé\"}\n\n"
            "data: {\"type\":\"response.output_text.delta\",\"delta\":\"llo\"}\n\n"
            "data: {\"type\":\"response.output_item.added\",\"output_index\":1,\"item\":{\"type\":\"function_call\",\"call_id\":\"c1\",\"name\":\"t\",\"arguments\":\"\"}}\n\n"
            "data: {\"type\":\"response.function_call_arguments.delta\",\"output_index\":1,\"delta\":\"{\\\"a\\\":1}\"}\n\n"
            "data: {\"type\":\"response.completed\",\"response\":{\"output\":[{\"type\":\"reasoning\",\"id\":\"r\"},{\"type\":\"function_call\",\"call_id\":\"c1\",\"name\":\"t\",\"arguments\":\"{\\\"a\\\":1}\"}],\"usage\":{\"input_tokens\":5,\"output_tokens\":2,\"total_tokens\":7}}}\n\n") << 7;
        QTest::newRow("anthropic") << ai::ProviderKind::Anthropic << QByteArray(
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":5,\"output_tokens\":1}}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Héllo\"}}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"c1\",\"name\":\"t\",\"input\":{}}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"a\\\":1}\"}}\n\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":2}}\n\n"
            "data: {\"type\":\"message_stop\"}\n\n") << 7;
        QTest::newRow("gemini") << ai::ProviderKind::Gemini << QByteArray(
            "data: {\"event_type\":\"step.start\",\"index\":0,\"step\":{\"type\":\"thought\"}}\n\n"
            "data: {\"event_type\":\"step.delta\",\"index\":0,\"delta\":{\"type\":\"thought_signature\",\"signature\":\"sig\"}}\n\n"
            "data: {\"event_type\":\"step.stop\",\"index\":0}\n\n"
            "data: {\"event_type\":\"step.start\",\"index\":1,\"step\":{\"type\":\"model_output\",\"content\":[{\"type\":\"text\",\"text\":\"Hé\"}]}}\n\n"
            "data: {\"event_type\":\"step.delta\",\"index\":1,\"delta\":{\"type\":\"text\",\"text\":\"llo\"}}\n\n"
            "data: {\"event_type\":\"step.stop\",\"index\":1}\n\n"
            "data: {\"event_type\":\"step.start\",\"index\":2,\"step\":{\"type\":\"function_call\",\"id\":\"c1\",\"name\":\"t\",\"arguments\":{}}}\n\n"
            "data: {\"event_type\":\"step.delta\",\"index\":2,\"delta\":{\"type\":\"arguments_delta\",\"partial_arguments\":\"{\\\"a\\\":1}\"}}\n\n"
            "data: {\"event_type\":\"step.stop\",\"index\":2}\n\n"
            "data: {\"event_type\":\"interaction.completed\",\"interaction\":{\"status\":\"requires_action\",\"usage\":{\"total_input_tokens\":5,\"total_output_tokens\":2,\"total_tokens\":7}}}\n\n") << 7;
    }

    void streamReaders()
    {
        QFETCH(ai::ProviderKind, kind);
        QFETCH(QByteArray, stream);
        QFETCH(int, tokens);
        // Network chunks can split lines, events and UTF-8 sequences anywhere.
        for (const int chunk : {1, 7, int(stream.size())}) {
            ai::StreamReader reader(kind);
            QString text;
            for (int i = 0; i < stream.size(); i += chunk)
                text += reader.feed(stream.mid(i, chunk));
            text += reader.finish();
            QVERIFY2(!reader.failed(), qPrintable(reader.error()));
            QVERIFY(reader.isDone());
            QCOMPARE(text, QStringLiteral("Héllo"));
            const ai::Completion completion = reader.completion();
            QCOMPARE(completion.text, text);
            QCOMPARE(completion.toolCalls.size(), 1);
            QCOMPARE(completion.toolCalls.first(),
                     (ai::ToolCall{QStringLiteral("c1"), QStringLiteral("t"),
                                   QStringLiteral("{\"a\":1}")}));
            QCOMPARE(completion.usage.totalTokens, tokens);
            if (kind == ai::ProviderKind::Gemini) {
                QCOMPARE(completion.providerItems.size(), 3);
                QCOMPARE(completion.providerItems[0]["signature"].toString(), QStringLiteral("sig"));
                QCOMPARE(completion.providerItems[1]["content"][0]["text"].toString(), text);
                QCOMPARE(completion.providerItems[2]["arguments"]["a"].toInt(), 1);
            }
        }
    }

    void streamErrorsSurface()
    {
        ai::StreamReader reader(ai::ProviderKind::Anthropic);
        reader.feed("data: {\"type\":\"error\",\"error\":{\"message\":\"overloaded\"}}\n\n");
        QVERIFY(reader.error().contains(QStringLiteral("overloaded")));
    }

    void streamingClientRetriesBeforeText()
    {
        MockServer server;
        QVERIFY(server.start());
        server.extraHeaders = "Retry-After: 0\r\n";
        const QByteArray good = "data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\ndata: [DONE]\n\n";
        server.queue = {{503, "{}"}, {429, "{}"}, {200, good}};

        ai::ChatClient client;
        QSignalSpy content(&client, &ai::ChatClient::contentReceived);
        QSignalSpy completed(&client, &ai::ChatClient::completed);
        QSignalSpy failed(&client, &ai::ChatClient::failed);
        const ai::Configuration cfg =
            configFor(ai::ProviderKind::OpenAICompatible, server.endpoint(QStringLiteral("/v1")));
        const QList<ai::ChatMessage> messages{{QStringLiteral("user"), QStringLiteral("hi")}};
        client.stream(cfg, QStringLiteral("k"), messages, {}, 100);
        QTRY_COMPARE(completed.size(), 1);
        QCOMPARE(content.size(), 1);
        QCOMPARE(server.requestCount, 3);
        QVERIFY(!client.busy());

        // Text already shown must not be written twice.
        server.queue = {{200, "data: {\"choices\":[{\"delta\":{\"content\":\"half\"}}]}\n\ndata: broken\n\n"}};
        client.stream(cfg, QStringLiteral("k"), messages, {}, 100);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(server.requestCount, 4);
    }

    void redirectsAreRefused()
    {
        MockServer server;
        QVERIFY(server.start());
        server.responseStatus = 307;
        server.extraHeaders = "Location: " + server.endpoint(QStringLiteral("/elsewhere")).toUtf8() + "\r\n";
        ai::ChatClient client;
        const QString result = sendAndWait(
            client, configFor(ai::ProviderKind::OpenAICompatible, server.endpoint(QStringLiteral("/v1"))),
            QStringLiteral("k"), server);
        QVERIFY(result.contains(QStringLiteral("redirected")));
        QCOMPARE(server.requestCount, 1);
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(AssistantTest)
#include "AssistantTest.moc"
