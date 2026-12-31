#pragma once

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

// The image files that belong to a document. They live in “<name>_media” next
// to it; those of an untitled document wait in a staging folder until it is
// saved. Folders that Pandoc made, “<name>_files”, count as well.
namespace media {

// Spaces and the characters Markdown or an address gives a meaning are
// encoded; everything else stays readable.
QString encodedAddress(const QString &path);

struct ImportedImage
{
    QString address; // as written in the document
    QString path;
};

// Where a document's images go: next to it, or in the staging folder.
struct Place
{
    QString folder;   // the images themselves
    bool relative = false; // addresses name the folder, not the full path
};
Place mediaPlace(const QString &documentPath, const QString &baseDirectory);

// Brings a file into `place`. A file that is there already, or one with the
// same bytes, is used as it is.
std::optional<ImportedImage> importFile(const QString &source, const Place &place, QString *error);
// The name, without its extension, may be empty.
std::optional<ImportedImage> importData(const QByteArray &data, const QString &name, const Place &place,
                                        QString *error);
bool isImage(const QString &path);

// The file behind `address` when it is one of the document's own; else empty.
QString managedFile(const QString &address, const QString &documentPath, const QString &baseDirectory);
bool isStaged(const QString &path);
// The staging folder that holds `path`; empty when it isn't staged.
QString stagingFolderOf(const QString &path);

// Copies made for a document that is saved in another place.
struct Migration
{
    QHash<QString, QString> addresses; // old to new, only those that change
    QStringList created;
    bool createdFolder = false;
    QString folder;

    void undo() const;
};
std::optional<Migration> migrate(const QSet<QString> &addresses, const QString &oldPath, const QString &oldBase,
                                 const Place &destination, QString *error);

// Image Size: copies next to the original, named after a share of the text's
// width in percent. 0 is the original.
inline constexpr int kSizes[] = {0, 25, 50, 75};
QString sizedCopy(const QString &original, int percent);
// The image a copy was made from, or `path` itself.
QString originalOf(const QString &path);
int sizeOf(const QString &path);
bool canResize(const QString &path);
bool canResize(const QByteArray &data);
// Written to be shown `width` points wide, with up to twice the pixels where
// the format can say so. Never enlarged.
bool writeSizedCopy(const QString &original, const QString &copy, qreal width, QString *error);

// Discards the sized copies the saved Markdown no longer names.
QStringList discardUnusedCopies(const QString &documentPath, const QString &baseDirectory, const QString &markdown,
                                const std::function<bool(const QString &)> &discard);

} // namespace media
