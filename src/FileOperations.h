#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

// Changes to documents on disk. A document's media folders, “<name>_media”
// and “<name>_files”, always go with it, and the addresses that lead into them
// are rewritten; every other byte stays as it is.
namespace files {

struct Move
{
    QString from;
    QString to;
    QString canonicalFrom;     // before the move, for data kept by path
    QSet<QString> mediaFolders; // their old names
    // The file's content, when addresses in it changed.
    QByteArray before;
    QByteArray after;
    QDateTime modified; // before the move, for a document

    bool changesPlace() const { return from != to; }
    // Where `path` is now, or nothing when the move doesn't concern it.
    std::optional<QString> newPath(const QString &path) const;
};

bool isDocument(const QString &path);
// Why `path` can't be renamed to `name`; empty when it can.
QString nameProblem(const QString &path, const QString &name);

// Nothing is overwritten, and a failure leaves everything where it was. A
// document keeps its extension when `name` has none.
std::optional<Move> rename(const QString &path, const QString &name, QString *error);
std::optional<Move> move(const QString &path, const QString &folder, QString *error);
QString createDocument(const QString &folder, QString *error);
QString createFolder(const QString &folder, QString *error);
QString duplicate(const QString &path, QString *error);
// Copies documents in, with their media. Stops at the first that fails.
QStringList importDocuments(const QStringList &paths, const QString &folder, QString *error);
bool trash(const QString &path, QString *error);
bool isMediaFolderOf(const QString &folder, const QString &document);
// Puts a media folder that went missing back at `expected`.
bool restoreMedia(const QString &folder, const QString &expected, bool move, QString *error);

// Hands on what is kept about documents that aren't open: their settings,
// unsaved work and assistant history. `open` holds paths from before the move.
void followMove(const Move &move, const QSet<QString> &open);

struct LinkEdit
{
    qsizetype at = 0;
    qsizetype length = 0;
    QString text;
};

struct Relocation
{
    QString from;
    QString to;
    QSet<QString> mediaFolders;
    // A copy also has its other relative links pointed at the same files.
    bool rebase = false;
    std::function<bool(const QString &)> exists = {};
};

// In order. Code is left alone.
QList<LinkEdit> linkEdits(const QString &markdown, const Relocation &relocation);
QString applied(const QString &markdown, const QList<LinkEdit> &edits);
// Nothing when the address stays as it is.
std::optional<QString> relocatedAddress(const QString &address, const Relocation &relocation);
QString relativePath(const QString &folder, const QString &target);

} // namespace files
