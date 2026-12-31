#include "Storage.h"

#include "ai/Session.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThreadPool>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

namespace storage {

namespace {

QString g_root;
// Cleanup rewrites the document settings while the app may be saving some.
QMutex g_metadataMutex;

QString tr(const char *text) { return QCoreApplication::translate("Storage", text); }

QString child(const QString &folder, const QString &name) { return folder + u'/' + name; }

qint64 sizeOf(const QString &path)
{
    const QFileInfo info(path);
    if (info.isFile() && !info.isSymLink())
        return info.size();
    if (!info.isDir())
        return 0;
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

void flushLater(const QString &path)
{
    static QThreadPool pool; // waits for what is left when the app quits
    pool.setMaxThreadCount(1);
    pool.start([name = QFile::encodeName(path)] {
        const int file = ::open(name.constData(), O_RDONLY | O_CLOEXEC);
        if (file < 0)
            return; // already removed
        if (::fsync(file) != 0)
            qWarning("%s could not be flushed to the disk: %s", name.constData(), qUtf8Printable(qt_error_string(errno)));
        ::close(file);
    });
}

QJsonObject readObject(const QString &path)
{
    QByteArray data;
    return readFile(path, &data) ? QJsonDocument::fromJson(data).object() : QJsonObject();
}

} // namespace

// MARK: - Locations and files

QString root()
{
    return g_root.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        : g_root;
}

void setRoot(const QString &path) { g_root = path; }
QString aiSessions() { return child(root(), QStringLiteral("AI Sessions")); }
QString recovery() { return child(root(), QStringLiteral("Recovery")); }
QString documentMetadata()
{
    return child(root(), QStringLiteral("Document Metadata/records.json"));
}
QString aiMetadata() { return child(root(), QStringLiteral("AI Metadata")); }
QString mediaStaging()
{
    return g_root.isEmpty() ? child(QDir::tempPath(), QStringLiteral("downword-media"))
                            : child(g_root, QStringLiteral("downword-media"));
}

bool writeFile(const QString &path, const QByteArray &data, QString *error)
{
    const QString folder = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(folder)) {
        if (error)
            *error = tr("The folder %1 could not be created.").arg(folder);
        return false;
    }
    // Not QSaveFile, which waits for the disk and can hold up the window for
    // seconds. The new file still takes the old one's place in one step.
    QTemporaryFile file(path + QStringLiteral(".XXXXXX")); // readable by the owner only
    QString problem;
    if (file.open() && file.write(data) == data.size() && file.flush()) {
        if (::rename(QFile::encodeName(file.fileName()).constData(), QFile::encodeName(path).constData()) == 0) {
            file.setAutoRemove(false);
            flushLater(path);
            return true;
        }
        problem = qt_error_string(errno);
    }
    if (error)
        *error = problem.isEmpty() ? file.errorString() : problem;
    return false;
}

bool readFile(const QString &path, QByteArray *data, QString *error)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        *data = file.readAll();
        if (file.error() == QFile::NoError)
            return true;
    }
    if (error)
        *error = file.errorString();
    return false;
}

bool removePath(const QString &path, QString *error)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return true;
    const bool removed = info.isDir() && !info.isSymLink() ? QDir(path).removeRecursively()
                                                           : QFile::remove(path);
    if (!removed && error)
        *error = tr("%1 could not be deleted.").arg(info.fileName());
    return removed;
}

QString toISO(const QDateTime &date) { return date.toUTC().toString(Qt::ISODateWithMs); }
QDateTime fromISO(const QString &text) { return QDateTime::fromString(text, Qt::ISODateWithMs); }

// MARK: - Identity

namespace identity {

QString digest(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString canonicalPath(const QString &path)
{
    const QFileInfo info(path);
    const QString whole = info.canonicalFilePath();
    if (!whole.isEmpty())
        return whole;
    // A file that doesn't exist yet still sits in a folder that may be a link.
    const QString folder = QFileInfo(info.absolutePath()).canonicalFilePath();
    return folder.isEmpty() ? QDir::cleanPath(info.absoluteFilePath())
                            : QDir::cleanPath(child(folder, info.fileName()));
}

QString key(const QString &filePath, const QUuid &documentId)
{
    if (filePath.isEmpty())
        return QStringLiteral("untitled-") + documentId.toString(QUuid::WithoutBraces).toLower();
    return QStringLiteral("file-") + digest(canonicalPath(filePath).toUtf8());
}

bool isUntitled(const QString &key) { return key.startsWith(QLatin1String("untitled-")); }

} // namespace identity

IdentityRecord IdentityRecord::make(const QString &filePath, const QDateTime &now)
{
    IdentityRecord record;
    record.saved = !filePath.isEmpty();
    if (record.saved)
        record.lastKnownPath = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    record.createdAt = now;
    record.lastAccessedAt = now;
    return record;
}

bool IdentityRecord::recordsPath(const QString &filePath) const
{
    return saved && !lastKnownPath.isEmpty()
        && identity::canonicalPath(lastKnownPath) == identity::canonicalPath(filePath);
}

std::optional<bool> IdentityRecord::documentExists() const
{
    if (!saved || lastKnownPath.isEmpty())
        return std::nullopt;
    const QFileInfo info(lastKnownPath);
    if (info.exists())
        return true;
    // Without its folder the file may be on a drive that isn't mounted.
    if (!QFileInfo::exists(info.absolutePath()))
        return std::nullopt;
    return false;
}

QJsonObject IdentityRecord::toJson() const
{
    QJsonObject object{{"schemaVersion", 1},
                       {"kind", saved ? "saved" : "untitled"},
                       {"createdAt", toISO(createdAt)},
                       {"lastAccessedAt", toISO(lastAccessedAt)}};
    if (!lastKnownPath.isEmpty())
        object["lastKnownPath"] = lastKnownPath;
    return object;
}

std::optional<IdentityRecord> IdentityRecord::fromJson(const QJsonObject &object)
{
    IdentityRecord record;
    record.saved = object["kind"].toString() == QLatin1String("saved");
    record.lastKnownPath = object["lastKnownPath"].toString();
    record.createdAt = fromISO(object["createdAt"].toString());
    record.lastAccessedAt = fromISO(object["lastAccessedAt"].toString());
    if (!record.lastAccessedAt.isValid())
        return std::nullopt;
    return record;
}

// MARK: - Recovery drafts

QString RecoveryStore::draftPath(const QString &filePath, const QUuid &documentId) const
{
    const QString key = identity::key(filePath, documentId);
    return child(m_root, (filePath.isEmpty() ? key : QStringLiteral("saved-") + key)
                             + QStringLiteral(".json"));
}

bool RecoveryStore::save(const RecoveryDraft &draft, QString *error) const
{
    QJsonObject object{{"documentID", draft.documentId.toString(QUuid::WithoutBraces)},
                       {"displayName", draft.displayName},
                       {"markdown", draft.markdown},
                       {"updatedAt", toISO(draft.updatedAt)}};
    if (!draft.filePath.isEmpty())
        object["sourceURL"] = QFileInfo(draft.filePath).absoluteFilePath();
    return writeFile(draftPath(draft.filePath, draft.documentId),
                     QJsonDocument(object).toJson(QJsonDocument::Compact), error);
}

std::optional<RecoveryDraft> RecoveryStore::read(const QString &path)
{
    const QJsonObject object = readObject(path);
    RecoveryDraft draft;
    draft.documentId = QUuid::fromString(object["documentID"].toString());
    draft.filePath = object["sourceURL"].toString();
    draft.displayName = object["displayName"].toString();
    draft.markdown = object["markdown"].toString();
    draft.updatedAt = fromISO(object["updatedAt"].toString());
    if (draft.documentId.isNull() || !draft.updatedAt.isValid())
        return std::nullopt;
    return draft;
}

std::optional<RecoveryDraft> RecoveryStore::draft(const QString &filePath,
                                                  const QUuid &documentId) const
{
    const QString path = draftPath(filePath, documentId);
    std::optional<RecoveryDraft> found = read(path);
    if (!found || filePath.isEmpty())
        return found;
    const QFileInfo file(filePath);
    if (file.exists() && file.lastModified() > found->updatedAt) {
        QFile::remove(path);
        return std::nullopt;
    }
    return found;
}

QList<RecoveryDraft> RecoveryStore::untitledDrafts() const
{
    QList<RecoveryDraft> drafts;
    const QStringList names =
        QDir(m_root).entryList({QStringLiteral("untitled-*.json")}, QDir::Files);
    for (const QString &name : names) {
        if (const std::optional<RecoveryDraft> found = read(child(m_root, name)))
            drafts.append(*found);
    }
    std::sort(drafts.begin(), drafts.end(), [](const RecoveryDraft &a, const RecoveryDraft &b) {
        return a.updatedAt > b.updatedAt;
    });
    return drafts;
}

bool RecoveryStore::remove(const QString &filePath, const QUuid &documentId) const
{
    return removePath(draftPath(filePath, documentId));
}

void RecoveryStore::relocate(const std::function<std::optional<QString>(const QString &)> &newPath,
                             const std::function<QString(const QString &)> &rewritten,
                             const QDateTime &modified) const
{
    for (const QString &name : QDir(m_root).entryList({QStringLiteral("saved-*.json")}, QDir::Files)) {
        const QString path = child(m_root, name);
        std::optional<RecoveryDraft> found = read(path);
        const auto target = found ? newPath(found->filePath) : std::nullopt;
        if (!target)
            continue;
        if ((modified.isValid() ? modified : QFileInfo(*target).lastModified()) > found->updatedAt) {
            removePath(path);
            continue;
        }
        found->filePath = *target;
        found->markdown = rewritten(found->markdown);
        // The file may just have been written to as well.
        found->updatedAt = QDateTime::currentDateTimeUtc();
        if (save(*found))
            removePath(path);
    }
}

// MARK: - Document settings

QJsonObject MetadataStore::metadata(const QString &filePath) const
{
    const QString key = identity::canonicalPath(filePath);
    return readObject(m_path)["records"].toObject()[key].toObject()["metadata"].toObject();
}

bool MetadataStore::save(const QJsonObject &metadata, const QString &filePath) const
{
    const QMutexLocker lock(&g_metadataMutex);
    const QString key = identity::canonicalPath(filePath);
    QJsonObject records = readObject(m_path)["records"].toObject();
    if (metadata.isEmpty()) {
        if (!records.contains(key))
            return true;
        records.remove(key);
    } else {
        records[key] = QJsonObject{{"lastAccessDate", toISO(QDateTime::currentDateTimeUtc())},
                                   {"metadata", metadata}};
    }
    return writeFile(m_path,
                     QJsonDocument(QJsonObject{{"version", 1}, {"records", records}})
                         .toJson(QJsonDocument::Compact));
}

bool MetadataStore::migrate(const QString &oldPath, const QString &newPath) const
{
    if (identity::canonicalPath(oldPath) == identity::canonicalPath(newPath))
        return true;
    const QJsonObject existing = metadata(oldPath);
    return existing.isEmpty() || (save(existing, newPath) && save({}, oldPath));
}

bool MetadataStore::relocate(const std::function<std::optional<QString>(const QString &)> &newPath) const
{
    const QMutexLocker lock(&g_metadataMutex);
    const QJsonObject records = readObject(m_path)["records"].toObject();
    QJsonObject moved = records;
    for (auto it = records.begin(); it != records.end(); ++it) {
        if (const auto path = newPath(it.key())) {
            moved.remove(it.key());
            moved[identity::canonicalPath(*path)] = it.value();
        }
    }
    return moved == records
        || writeFile(m_path, QJsonDocument(QJsonObject{{"version", 1}, {"records", moved}})
                                 .toJson(QJsonDocument::Compact));
}

int MetadataStore::prune(const QDateTime &cutoff, bool missingFiles,
                         const QSet<QString> &livePaths, bool *failed) const
{
    const QMutexLocker lock(&g_metadataMutex);
    const QJsonObject records = readObject(m_path)["records"].toObject();
    QSet<QString> live;
    for (const QString &path : livePaths)
        live.insert(identity::canonicalPath(path));
    QJsonObject kept = records;
    for (auto it = records.begin(); it != records.end(); ++it) {
        if (live.contains(it.key()))
            continue;
        const QDateTime used = fromISO(it.value().toObject()["lastAccessDate"].toString());
        const bool expired = cutoff.isValid() && used.isValid() && used < cutoff;
        const bool missing =
            missingFiles && IdentityRecord::make(it.key()).documentExists() == false;
        if (expired || missing)
            kept.remove(it.key());
    }
    const int removed = int(records.size() - kept.size());
    if (removed == 0)
        return 0;
    if (!writeFile(m_path,
                   QJsonDocument(QJsonObject{{"version", 1}, {"records", kept}})
                       .toJson(QJsonDocument::Compact))) {
        if (failed)
            *failed = true;
        return 0;
    }
    return removed;
}

// MARK: - Usage

qint64 Usage::total() const
{
    qint64 sum = 0;
    for (const UsageCategory &category : categories)
        sum += category.bytes;
    return sum;
}

Usage measureUsage()
{
    qint64 chats = 0, checkpoints = 0, attachments = 0;
    Usage usage;
    const QDir sessions(aiSessions());
    const QStringList folders = sessions.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : folders) {
        const QString folder = sessions.filePath(name);
        if (name == QLatin1String("Attachment Assets")) {
            attachments += sizeOf(folder);
            continue;
        }
        ++usage.documentCount;
        chats += sizeOf(child(folder, "chats")) + sizeOf(child(folder, "index.json"));
        checkpoints +=
            sizeOf(child(folder, "checkpoints.json")) + sizeOf(child(folder, "snapshots"));
        attachments += sizeOf(child(folder, "attachments.json"))
            + sizeOf(child(folder, "attachment-text"));
    }
    usage.categories = {
        {"chats", tr("AI chats"), chats},
        {"checkpoints", tr("AI restore points"), checkpoints},
        {"attachments", tr("AI attachments"), attachments},
        {"recovery", tr("Recovery drafts"), sizeOf(recovery())},
        {"metadata", tr("Document settings"), sizeOf(QFileInfo(documentMetadata()).path())},
        {"models", tr("Model lists"), sizeOf(aiMetadata())},
        {"media", tr("Temporary images"), sizeOf(mediaStaging())},
    };
    return usage;
}

// MARK: - Maintenance

namespace {

void sweepSessions(const MaintenanceContext &context, MaintenanceResult &result)
{
    const ai::SessionStore store;
    QSet<QString> recoverable;
    for (const RecoveryDraft &draft : RecoveryStore().untitledDrafts()) {
        if (!context.retentionCutoff.isValid() || draft.updatedAt >= context.retentionCutoff)
            recoverable.insert(identity::key({}, draft.documentId));
    }

    const QStringList identities = store.identities();
    for (const QString &id : identities) {
        if (context.liveIdentities.contains(id) || recoverable.contains(id))
            continue;
        // An untitled session belongs to one editing session, so anything
        // left behind comes from a crash.
        bool remove = identity::isUntitled(id);
        if (!remove) {
            const std::optional<IdentityRecord> record = store.identityRecord(id);
            if (!record)
                continue;
            remove = (context.retentionCutoff.isValid()
                      && record->lastAccessedAt < context.retentionCutoff)
                || (context.deletesDataForMissingFiles && record->documentExists() == false);
        }
        if (!remove)
            continue;
        if (store.clear(id))
            ++result.removedSessions;
        else
            result.hadFailures = true;
    }
}

void sweepRecovery(const MaintenanceContext &context, MaintenanceResult &result)
{
    if (!context.retentionCutoff.isValid())
        return;
    QSet<QString> live;
    for (const QString &path : context.liveDrafts)
        live.insert(QFileInfo(path).absoluteFilePath());
    const QFileInfoList files =
        QDir(recovery()).entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    for (const QFileInfo &file : files) {
        const auto content = RecoveryStore::read(file.absoluteFilePath());
        if (live.contains(file.absoluteFilePath())
            || (content ? content->updatedAt : file.lastModified()) >= context.retentionCutoff)
            continue;
        if (QFile::remove(file.absoluteFilePath()))
            ++result.removedDrafts;
        else
            result.hadFailures = true;
    }
}

void sweepStaging(const MaintenanceContext &context, MaintenanceResult &result)
{
    QSet<QString> live;
    for (const QString &path : context.liveStagingDirectories)
        live.insert(QFileInfo(path).absoluteFilePath());
    // Unsaved work that is still to be opened needs its images as well.
    QStringList drafts;
    for (const QFileInfo &file : QDir(recovery()).entryInfoList({QStringLiteral("*.json")}, QDir::Files))
        if (const auto draft = RecoveryStore::read(file.absoluteFilePath()))
            drafts << draft->markdown;
    const auto inDraft = [&drafts](const QString &name) {
        return std::any_of(drafts.cbegin(), drafts.cend(), [&](const QString &text) { return text.contains(name); });
    };
    const QFileInfoList folders =
        QDir(mediaStaging()).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    for (const QFileInfo &folder : folders) {
        if (live.contains(folder.absoluteFilePath()) || inDraft(folder.fileName()))
            continue;
        if (removePath(folder.absoluteFilePath()))
            ++result.removedStagingDirectories;
        else
            result.hadFailures = true;
    }
}

} // namespace

MaintenanceResult runMaintenance(const MaintenanceContext &context)
{
    MaintenanceResult result;
    sweepSessions(context, result);
    sweepRecovery(context, result);
    sweepStaging(context, result);
    result.removedMetadataRecords =
        MetadataStore().prune(context.retentionCutoff, context.deletesDataForMissingFiles,
                              context.livePaths, &result.hadFailures);
    return result;
}

CleanupPreferences CleanupPreferences::load()
{
    const QSettings settings;
    CleanupPreferences preferences;
    const int days = settings.value("storage/retentionDays", 0).toInt();
    preferences.retentionDays = retentionChoices().contains(days) ? days : 0;
    preferences.deletesDataForMissingFiles =
        settings.value("storage/deletesDataForMissingFiles", false).toBool();
    preferences.lastSweep = fromISO(settings.value("storage/lastSweep").toString());
    return preferences;
}

void CleanupPreferences::save() const
{
    QSettings settings;
    settings.setValue("storage/retentionDays", retentionDays);
    settings.setValue("storage/deletesDataForMissingFiles", deletesDataForMissingFiles);
    if (lastSweep.isValid())
        settings.setValue("storage/lastSweep", toISO(lastSweep));
}

void CleanupPreferences::noteSweep()
{
    QSettings().setValue("storage/lastSweep", toISO(QDateTime::currentDateTimeUtc()));
}

QDateTime CleanupPreferences::cutoff(const QDateTime &now) const
{
    return retentionDays > 0 ? now.addDays(-retentionDays) : QDateTime();
}

} // namespace storage
