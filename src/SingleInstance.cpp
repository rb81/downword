#include "SingleInstance.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>

namespace {

constexpr int kTimeoutMs = 3000;
constexpr qint64 kMaximumMessage = 1 << 20;

QString defaultSocketPath()
{
    QString folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    // The one runtime folder that every sandbox of the app shares.
    if (const QString id = qEnvironmentVariable("FLATPAK_ID"); !id.isEmpty())
        folder += QStringLiteral("/app/") + id;
    return folder + QStringLiteral("/downword.sock");
}

} // namespace

SingleInstance::SingleInstance(const QString &socketPath, QObject *parent)
    : QObject(parent), m_path(socketPath.isEmpty() ? defaultSocketPath() : socketPath)
{
}

bool SingleInstance::handOver(const QStringList &paths, const QByteArray &activationToken)
{
    QLocalSocket socket;
    socket.connectToServer(m_path);
    if (!socket.waitForConnected(kTimeoutMs))
        return false;
    const QJsonObject message{{"paths", QJsonArray::fromStringList(paths)},
                              {"activationToken", QString::fromLatin1(activationToken)}};
    socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    // Without an answer the files would be lost with this process.
    return socket.waitForReadyRead(kTimeoutMs) && socket.readAll().startsWith("ok");
}

bool SingleInstance::listen()
{
    if (m_server)
        return true;
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &SingleInstance::accept);
    if (m_server->listen(m_path))
        return true;
    // Left behind by a crash, unless something still answers.
    QLocalSocket probe;
    probe.connectToServer(m_path);
    if (!probe.waitForConnected(kTimeoutMs) && QLocalServer::removeServer(m_path)
        && m_server->listen(m_path))
        return true;
    delete m_server;
    m_server = nullptr;
    return false;
}

void SingleInstance::accept()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        const auto read = [this, socket] {
            if (!socket->canReadLine()) {
                if (socket->bytesAvailable() > kMaximumMessage)
                    socket->abort();
                return;
            }
            const QJsonObject message = QJsonDocument::fromJson(socket->readLine()).object();
            socket->write("ok\n");
            socket->flush();
            QStringList paths;
            for (const QJsonValue &path : message["paths"].toArray())
                paths << path.toString();
            emit opened(paths, message["activationToken"].toString().toLatin1());
        };
        connect(socket, &QLocalSocket::readyRead, this, read);
        read();
    }
}
