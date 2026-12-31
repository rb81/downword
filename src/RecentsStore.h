#pragma once

#include "FileOperations.h"

#include <QObject>
#include <QStringList>

// Persists the File > Open Recent list, ported from macOS
// RecentDocumentsStore.swift. macOS stores security-scoped bookmarks so
// entries survive relaunch inside the sandbox; on the Linux desktop plain
// paths are used (Flatpak portal grants are a Phase 7 concern).
// Most-recent-first, deduplicated, capped at `limit`.
class RecentsStore : public QObject
{
    Q_OBJECT
public:
    explicit RecentsStore(QObject *parent = nullptr);

    QStringList documents() const { return m_documents; }

    void note(const QString &path);
    void remove(const QString &path);
    void clear();
    void follow(const files::Move &move);

    static constexpr int limit = 10;

signals:
    void changed();

private:
    void persist(const QStringList &documents);

    QStringList m_documents;
};
