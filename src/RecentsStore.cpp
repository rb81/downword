#include "RecentsStore.h"

#include <QFileInfo>
#include <QSettings>

RecentsStore::RecentsStore(QObject *parent) : QObject(parent)
{
    m_documents = QSettings().value(QStringLiteral("recents/documents")).toStringList();
}

void RecentsStore::note(const QString &path)
{
    const QFileInfo info(path);
    const QString standardized = info.exists() ? info.canonicalFilePath()
                                               : info.absoluteFilePath();
    if (standardized.isEmpty())
        return;

    QStringList updated;
    updated.reserve(limit);
    updated.append(standardized);
    for (const QString &existing : m_documents) {
        if (existing != standardized && updated.size() < limit)
            updated.append(existing);
    }
    persist(updated);
}

void RecentsStore::remove(const QString &path)
{
    QStringList updated = m_documents;
    if (updated.removeAll(path) > 0)
        persist(updated);
}

void RecentsStore::follow(const files::Move &move)
{
    QStringList updated;
    for (const QString &path : std::as_const(m_documents)) {
        const auto moved = move.newPath(path);
        updated << (moved ? QFileInfo(*moved).canonicalFilePath() : path);
    }
    if (updated != m_documents)
        persist(updated);
}

void RecentsStore::clear()
{
    persist({});
}

void RecentsStore::persist(const QStringList &documents)
{
    m_documents = documents;
    QSettings().setValue(QStringLiteral("recents/documents"), m_documents);
    emit changed();
}
