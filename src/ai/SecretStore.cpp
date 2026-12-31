#include "SecretStore.h"

#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QSettings>
#include <QTimer>

#include <fcntl.h>
#include <unistd.h>

namespace ai {

QString EphemeralSecretStore::apiKey(const QString &account)
{
    return m_keys.value(account);
}

bool EphemeralSecretStore::setAPIKey(const QString &account, const QString &key)
{
    if (key.isEmpty())
        m_keys.remove(account);
    else
        m_keys.insert(account, key);
    return true;
}

namespace {

constexpr int kPortalTimeoutMs = 30000;

// A keystream from the master secret: SHA-256 in counter mode. The master
// secret itself never leaves the keyring; locally only the XOR of the keys
// with this stream exists.
QByteArray keystream(const QByteArray &master, qsizetype length)
{
    QByteArray out;
    out.reserve(length + 32);
    for (quint32 counter = 0; out.size() < length; ++counter) {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(master);
        const char block[4] = {char(counter >> 24), char(counter >> 16), char(counter >> 8), char(counter)};
        hash.addData(QByteArrayView(block, sizeof block));
        out += hash.result();
    }
    out.resize(length);
    return out;
}

QByteArray encryptWith(const QByteArray &master, const QByteArray &plain)
{
    QByteArray out = plain;
    const QByteArray stream = keystream(master, plain.size());
    for (qsizetype i = 0; i < out.size(); ++i)
        out[i] = char(out[i] ^ stream[i]);
    return out;
}

// Waits for the org.freedesktop.portal.Request Response signal.
class ResponseWaiter : public QObject
{
    Q_OBJECT
public:
    QEventLoop loop;
    uint response = 1;
    QVariantMap results;

public slots:
    void completed(uint r, const QVariantMap &res)
    {
        response = r;
        results = res;
        loop.quit();
    }
};

} // namespace

PortalSecretStore::PortalSecretStore(const QDBusConnection &bus) : m_bus(bus)
{
}

bool PortalSecretStore::ensureMasterSecret()
{
    if (!m_master.isEmpty())
        return true;
    m_lastError.clear();
    if (!m_bus.isConnected()) {
        m_lastError = QStringLiteral("No D-Bus session bus is available for the Secret portal.");
        return false;
    }

    int fds[2];
    if (::pipe(fds) != 0) {
        m_lastError = QStringLiteral("Could not open a pipe for the Secret portal.");
        return false;
    }
    {
        // The portal writes the master secret into this fd.
        const QDBusUnixFileDescriptor writer(fds[1]);
        QVariantMap options{{QStringLiteral("handle_token"), QStringLiteral("downword")}};
        if (!m_token.isEmpty())
            options.insert(QStringLiteral("token"), m_token);
        QDBusMessage message = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Secret"), QStringLiteral("RetrieveSecret"));
        message.setArguments({QVariant::fromValue(writer), options});
        const QDBusMessage reply = m_bus.call(message);
        ::close(fds[1]); // the portal holds its own copy; ours must close so reads see EOF
        if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
            ::close(fds[0]);
            m_lastError = QStringLiteral("The Secret portal did not answer: %1").arg(reply.errorMessage());
            return false;
        }
        const QString handle = reply.arguments().first().value<QDBusObjectPath>().path();

        ResponseWaiter waiter;
        // Empty service name: on a real bus the match is by path+interface, and
        // on a peer-to-peer connection (tests) the sender has no well-known name.
        m_bus.connect(QString(), handle,
                      QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                      &waiter, SLOT(completed(uint,QVariantMap)));
        QTimer::singleShot(kPortalTimeoutMs, &waiter.loop, &QEventLoop::quit);
        waiter.loop.exec();
        if (waiter.response != 0) {
            ::close(fds[0]);
            m_lastError = QStringLiteral("The Secret portal refused to hand out the master secret.");
            return false;
        }
        m_token = waiter.results.value(QStringLiteral("token")).toString();

        // Read the secret from the pipe, bounded: the portal writes it and
        // closes its end, but never block forever on a misbehaving peer.
        QByteArray secret;
        ::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL) | O_NONBLOCK);
        QElapsedTimer deadline;
        deadline.start();
        while (deadline.elapsed() < 5000) {
            char buffer[256];
            const ssize_t n = ::read(fds[0], buffer, sizeof buffer);
            if (n > 0) {
                secret.append(buffer, n);
                continue;
            }
            if (n == 0)
                break; // EOF: the portal closed its end
            usleep(5000); // EAGAIN: not written yet
        }
        ::close(fds[0]);
        if (secret.isEmpty()) {
            m_lastError = QStringLiteral("The Secret portal returned an empty master secret.");
            return false;
        }
        m_master = secret;
        return true;
    }
}

void PortalSecretStore::loadKeys()
{
    if (m_loaded)
        return;
    m_loaded = true;
    if (!ensureMasterSecret())
        return;
    const QSettings settings;
    const QString blob = settings.value(QStringLiteral("ai/encryptedKeys")).toString();
    if (blob.isEmpty())
        return;
    const QByteArray plain = encryptWith(m_master, QByteArray::fromBase64(blob.toUtf8()));
    const QJsonObject root = QJsonDocument::fromJson(plain).object();
    if (root.value(QStringLiteral("v")).toInt() != 1) {
        m_lastError = QStringLiteral("The stored API keys could not be decrypted; enter them again.");
        return;
    }
    const QJsonObject keys = root.value(QStringLiteral("keys")).toObject();
    for (auto it = keys.begin(); it != keys.end(); ++it)
        m_keys.insert(it.key(), it.value().toString());
}

bool PortalSecretStore::persistKeys()
{
    if (!ensureMasterSecret())
        return false;
    QJsonObject keys;
    for (auto it = m_keys.begin(); it != m_keys.end(); ++it)
        keys.insert(it.key(), it.value());
    QJsonObject root;
    root.insert(QStringLiteral("v"), 1);
    root.insert(QStringLiteral("keys"), keys);
    const QByteArray plain = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QSettings settings;
    settings.setValue(QStringLiteral("ai/encryptedKeys"),
                      QString::fromLatin1(encryptWith(m_master, plain).toBase64()));
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QString PortalSecretStore::apiKey(const QString &account)
{
    loadKeys();
    return m_keys.value(account);
}

bool PortalSecretStore::setAPIKey(const QString &account, const QString &key)
{
    loadKeys();
    if (!ensureMasterSecret())
        return false; // never stored in plaintext; lastError says why
    if (key.isEmpty())
        m_keys.remove(account);
    else
        m_keys.insert(account, key);
    return persistKeys();
}

} // namespace ai

#include "SecretStore.moc"
