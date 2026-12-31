#include "MediaFiles.h"

#include "DocumentImages.h"
#include "storage/Storage.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace media {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("media", text);
}

bool isInside(const QString &path, const QString &folder)
{
    return !folder.isEmpty() && QDir::cleanPath(path).startsWith(QDir::cleanPath(folder) + QLatin1Char('/'));
}

ImportedImage imported(const QString &path, const Place &place)
{
    const QString name = place.relative
        ? QFileInfo(place.folder).fileName() + QLatin1Char('/') + QDir(place.folder).relativeFilePath(path)
        : path;
    return {encodedAddress(name), path};
}

bool sameBytes(const QString &a, const QString &b)
{
    QFile first(a), second(b);
    if (!first.open(QIODevice::ReadOnly) || !second.open(QIODevice::ReadOnly) || first.size() != second.size())
        return false;
    while (!first.atEnd()) {
        const QByteArray bytes = first.read(256 * 1024);
        if (bytes.isEmpty() || bytes != second.read(bytes.size()))
            return false;
    }
    return true;
}

QString identicalFile(const QString &source, const QString &folder)
{
    const qint64 size = QFileInfo(source).size();
    for (const QFileInfo &file : QDir(folder).entryInfoList(QDir::Files, QDir::Name))
        if (file.size() == size && sameBytes(file.filePath(), source))
            return file.filePath();
    return {};
}

QString freeName(const QString &folder, const QString &name)
{
    const QDir dir(folder);
    if (!dir.exists(name))
        return dir.filePath(name);
    const QFileInfo info(name);
    const QString suffix = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
    for (int i = 2;; ++i) {
        const QString candidate = QStringLiteral("%1-%2%3").arg(info.completeBaseName()).arg(i).arg(suffix);
        if (!dir.exists(candidate))
            return dir.filePath(candidate);
    }
}

bool copyInto(const QString &source, const QString &target, QString *error)
{
    QFile file(source);
    if (!file.copy(target)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    // A copy of a read-only file has to be removable.
    QFile::setPermissions(target, QFile::permissions(target) | QFile::WriteOwner);
    return true;
}

bool makeFolder(const QString &folder, QString *error)
{
    if (QDir().mkpath(folder))
        return true;
    if (error)
        *error = tr("The folder “%1” couldn't be created.").arg(QFileInfo(folder).fileName());
    return false;
}

// 0 when the name doesn't end like a copy's.
int percentInName(const QString &path)
{
    const QString stem = QFileInfo(path).completeBaseName();
    for (const int percent : kSizes) {
        const QString ending = QStringLiteral("_%1").arg(percent);
        if (percent && stem.endsWith(ending) && stem.size() > ending.size())
            return percent;
    }
    return 0;
}

bool keepsDensity(const QByteArray &format)
{
    return format == "png" || format == "jpeg" || format == "jpg";
}

} // namespace

QString encodedAddress(const QString &path)
{
    QString out;
    for (const QChar c : path) {
        if (c.unicode() <= 0x20 || c.unicode() == 0x7f || QStringLiteral("%?#<>()[]\\\"").contains(c))
            out += QStringLiteral("%%1").arg(uint(c.unicode()), 2, 16, QLatin1Char('0')).toUpper();
        else
            out += c;
    }
    return out;
}

Place mediaPlace(const QString &documentPath, const QString &baseDirectory)
{
    return {QDir(baseDirectory).filePath(QFileInfo(documentPath).completeBaseName() + QStringLiteral("_media")), true};
}

std::optional<ImportedImage> importFile(const QString &source, const Place &place, QString *error)
{
    const QString path = QDir::cleanPath(QFileInfo(source).absoluteFilePath());
    if (isInside(path, place.folder))
        return imported(path, place);
    if (!makeFolder(place.folder, error))
        return std::nullopt;
    if (const QString same = identicalFile(path, place.folder); !same.isEmpty())
        return imported(same, place);
    const QString target = freeName(place.folder, QFileInfo(path).fileName());
    if (!copyInto(path, target, error))
        return std::nullopt;
    return imported(target, place);
}

std::optional<ImportedImage> importData(const QByteArray &data, const QString &name, const Place &place,
                                        QString *error)
{
    QByteArray bytes = data;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    if (!reader.canRead() || reader.read().isNull()) {
        if (error)
            *error = tr("This isn't an image Downword can open.");
        return std::nullopt;
    }
    if (!makeFolder(place.folder, error))
        return std::nullopt;
    for (const QFileInfo &file : QDir(place.folder).entryInfoList(QDir::Files, QDir::Name)) {
        QFile existing(file.filePath());
        if (file.size() == data.size() && existing.open(QIODevice::ReadOnly) && existing.readAll() == data)
            return imported(file.filePath(), place);
    }
    const QString suffix = QMimeDatabase().mimeTypeForData(data).preferredSuffix();
    QString stem = QFileInfo(name).completeBaseName();
    if (stem.isEmpty())
        stem = tr("Image");
    QSaveFile file(freeName(place.folder, stem + QLatin1Char('.')
                                + (suffix.isEmpty() ? QString::fromLatin1(reader.format()) : suffix)));
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return std::nullopt;
    }
    return imported(file.fileName(), place);
}

bool isImage(const QString &path)
{
    if (!QFileInfo(path).isFile())
        return false;
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    return reader.canRead() && !reader.read().isNull();
}

bool isStaged(const QString &path)
{
    return isInside(path, storage::mediaStaging());
}

QString stagingFolderOf(const QString &path)
{
    if (!isStaged(path))
        return {};
    const QDir root(storage::mediaStaging());
    return root.filePath(root.relativeFilePath(QDir::cleanPath(path)).section(QLatin1Char('/'), 0, 0));
}

QString managedFile(const QString &address, const QString &documentPath, const QString &baseDirectory)
{
    if (DocumentImages::isRemote(address))
        return {};
    const QString path = DocumentImages::localPath(address, baseDirectory);
    if (path.isEmpty() || isStaged(path))
        return path;
    if (documentPath.isEmpty() || QDir::isAbsolutePath(address) || baseDirectory.isEmpty())
        return {};
    const QString stem = QFileInfo(documentPath).completeBaseName();
    for (const auto *ending : {"_media", "_files"})
        if (isInside(path, QDir(baseDirectory).filePath(stem + QLatin1String(ending))))
            return path;
    return {};
}

void Migration::undo() const
{
    for (const QString &file : created)
        QFile::remove(file);
    if (createdFolder)
        QDir().rmdir(folder);
}

std::optional<Migration> migrate(const QSet<QString> &addresses, const QString &oldPath, const QString &oldBase,
                                 const Place &destination, QString *error)
{
    Migration migration;
    migration.folder = destination.folder;
    migration.createdFolder = !QFileInfo::exists(destination.folder);
    QStringList sorted(addresses.begin(), addresses.end());
    sorted.sort();
    for (const QString &address : std::as_const(sorted)) {
        const QString source = managedFile(address, oldPath, oldBase);
        // One that is gone already stays as it is written.
        if (source.isEmpty() || !QFileInfo(source).isFile() || isInside(source, destination.folder))
            continue;
        if (!makeFolder(destination.folder, error)) {
            migration.undo();
            return std::nullopt;
        }
        QString target = identicalFile(source, destination.folder);
        if (target.isEmpty()) {
            target = freeName(destination.folder, QFileInfo(source).fileName());
            if (!copyInto(source, target, error)) {
                migration.undo();
                return std::nullopt;
            }
            migration.created << target;
        }
        // A sized copy leads back to its original only next to it.
        const QString original = originalOf(source);
        if (const int percent = sizeOf(source); percent && QFileInfo(original).isFile()) {
            const QString beside = QFileInfo(target).dir().filePath(QFileInfo(original).fileName());
            if (sizedCopy(beside, percent) == target && !QFileInfo::exists(beside)
                && copyInto(original, beside, nullptr))
                migration.created << beside;
        }
        migration.addresses.insert(address, imported(target, destination).address);
    }
    return migration;
}

QString sizedCopy(const QString &original, int percent)
{
    if (!percent)
        return original;
    const QFileInfo info(original);
    return info.dir().filePath(QStringLiteral("%1_%2").arg(info.completeBaseName()).arg(percent)
                               + (info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix()));
}

QString originalOf(const QString &path)
{
    const int percent = percentInName(path);
    if (!percent)
        return path;
    const QFileInfo info(path);
    QString stem = info.completeBaseName();
    stem.chop(QStringLiteral("_%1").arg(percent).size());
    const QString original = info.dir().filePath(
        stem + (info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix()));
    return QFileInfo::exists(original) ? original : path;
}

int sizeOf(const QString &path)
{
    return originalOf(path) == path ? 0 : percentInName(path);
}

static bool resizable(QImageReader &reader)
{
    reader.setDecideFormatFromContent(true);
    const QByteArray format = reader.format();
    return reader.canRead() && format != "gif" && !format.startsWith("svg")
        && !(reader.supportsAnimation() && reader.imageCount() > 1)
        && QImageWriter::supportedImageFormats().contains(format);
}

bool canResize(const QString &path)
{
    QImageReader reader(path);
    return resizable(reader);
}

bool canResize(const QByteArray &data)
{
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    return resizable(reader);
}

bool writeSizedCopy(const QString &original, const QString &copy, qreal width, QString *error)
{
    QImageReader reader(original);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format();
    QImage image = reader.read();
    if (image.isNull() || width <= 0) {
        if (error)
            *error = tr("This file couldn't be opened as an image.");
        return false;
    }
    const int pixels = qMax(1, qRound(width * 96 / 72 * (keepsDensity(format) ? 2 : 1)));
    if (pixels < image.width())
        image = image.scaled(pixels, qMax(1, qRound(qreal(image.height()) * pixels / image.width())),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int perMeter = qRound(image.width() * 72 / width / 0.0254); // read back as `width`
    image.setDotsPerMeterX(perMeter);
    image.setDotsPerMeterY(perMeter);

    QSaveFile file(copy);
    if (file.open(QIODevice::WriteOnly)) {
        QImageWriter writer(&file, format);
        if (format != "png") // PNG is lossless; there it only trades time for size
            writer.setQuality(90);
        if (writer.write(image) && file.commit())
            return true;
    }
    if (error)
        *error = tr("The resized image couldn't be saved.");
    return false;
}

QStringList discardUnusedCopies(const QString &documentPath, const QString &baseDirectory, const QString &markdown,
                                const std::function<bool(const QString &)> &discard)
{
    QStringList unused;
    const QString stem = QFileInfo(documentPath).completeBaseName();
    for (const auto *ending : {"_media", "_files"}) {
        QDirIterator files(QDir(baseDirectory).filePath(stem + QLatin1String(ending)), QDir::Files,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString path = files.next(), name = files.fileName();
            if (sizeOf(path) && !markdown.contains(name) && !markdown.contains(encodedAddress(name))
                && !markdown.contains(QString::fromLatin1(QUrl::toPercentEncoding(name))))
                unused << path;
        }
    }
    unused.sort();
    unused.removeIf([&](const QString &path) { return !discard(path); });
    return unused;
}

} // namespace media
