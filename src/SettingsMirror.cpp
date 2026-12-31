#include "SettingsMirror.h"

#include "Timing.h"
#include "storage/Storage.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSettings>

namespace {
QString g_stored;
}

SettingsMirror::SettingsMirror(const QString &folder, QObject *parent) : QObject(parent)
{
    m_writer.setMaxThreadCount(1);
    const QSettings::Format format = QSettings().format();
    const QString stored = QSettings().fileName();
    QSettings::setPath(format, QSettings::UserScope, folder);
    const QString working = QSettings().fileName();
    // An unusable folder: carry on with the real file.
    if (working == stored || !QDir().mkpath(QFileInfo(working).absolutePath()))
        return;
    QFile::remove(working);
    if (QFile::exists(stored) && !QFile::copy(stored, working)) {
        QSettings::setPath(format, QSettings::UserScope,
                           QFileInfo(QFileInfo(stored).absolutePath()).absolutePath());
        return;
    }
    m_stored = g_stored = stored;
    m_working = working;
    storage::readFile(m_working, &m_persisted);

    m_settle.setSingleShot(true);
    m_settle.setInterval(300);
    connect(&m_settle, &QTimer::timeout, this, &SettingsMirror::persist);
    // The folder, as each save replaces the file.
    m_watcher.addPath(QFileInfo(m_working).absolutePath());
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_settle, qOverload<>(&QTimer::start));
}

SettingsMirror::~SettingsMirror()
{
    if (m_stored.isEmpty())
        return;
    persist();
    m_writer.waitForDone();
    g_stored.clear();
}

QString SettingsMirror::storedFileName()
{
    return g_stored.isEmpty() ? QSettings().fileName() : g_stored;
}

void SettingsMirror::persist()
{
    QByteArray data;
    if (!storage::readFile(m_working, &data) || data == m_persisted)
        return;
    m_persisted = data;
    m_writer.start([path = m_stored, data] {
        QElapsedTimer timer;
        timer.start();
        QString error;
        if (!storage::writeFile(path, data, &error))
            qWarning("Settings could not be saved: %s", qUtf8Printable(error));
        qCInfo(timingLog) << "settings written in the background in" << timer.elapsed() << "ms";
    });
}
