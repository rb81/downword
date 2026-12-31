#pragma once

#include <QObject>
#include <QStringList>

class QLocalServer;

// One running app per user. A second launch hands its files to the first,
// which keeps two processes from working on the same recovery data.
class SingleInstance : public QObject
{
    Q_OBJECT
public:
    // Empty: a socket in the user's runtime folder.
    explicit SingleInstance(const QString &socketPath = {}, QObject *parent = nullptr);

    // True when a running app took the files over.
    bool handOver(const QStringList &paths, const QByteArray &activationToken);
    // True when this is now the app that later launches talk to.
    bool listen();

signals:
    void opened(const QStringList &paths, const QByteArray &activationToken);

private:
    void accept();

    QString m_path;
    QLocalServer *m_server = nullptr;
};
