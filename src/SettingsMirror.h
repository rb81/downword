#pragma once

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QThreadPool>
#include <QTimer>

// QSettings flushes to the disk as it saves, which on a busy or slow disk holds
// up the interface for seconds. While this lives, QSettings works on a copy in
// memory-backed storage, and the real file is written in the background.
class SettingsMirror : public QObject
{
public:
    // Create before anything reads settings. `folder` has to be on fast storage.
    explicit SettingsMirror(const QString &folder, QObject *parent = nullptr);
    // Waits until the real file is up to date.
    ~SettingsMirror() override;

    // Where settings are kept for good, mirrored or not.
    static QString storedFileName();

private:
    void persist();

    QString m_stored;
    QString m_working;
    QByteArray m_persisted; // what the real file holds, or is about to
    QFileSystemWatcher m_watcher;
    QTimer m_settle;
    QThreadPool m_writer; // one thread, so writes stay in order
};
