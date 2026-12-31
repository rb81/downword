#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QUuid>

#include <functional>
#include <optional>

// Everything Downword keeps outside the user's documents: AI sessions, crash
// recovery drafts, per-document settings and model lists.
namespace storage {

// Where app data lives. Tests point the root at a temporary folder.
QString root();
void setRoot(const QString &path); // empty restores the default
QString aiSessions();
QString recovery();
QString documentMetadata();
QString aiMetadata();
QString mediaStaging();

// Atomic, readable by the owner only. Creates missing parent folders. The file
// is there on return; it is flushed to the disk in the background.
bool writeFile(const QString &path, const QByteArray &data, QString *error = nullptr);
// False with *error set on failure; a missing file reads as a failure too.
bool readFile(const QString &path, QByteArray *data, QString *error = nullptr);
// Removes a file or folder. A path that isn't there counts as removed.
bool removePath(const QString &path, QString *error = nullptr);
QString toISO(const QDateTime &date);
QDateTime fromISO(const QString &text);

// Names the data that belongs to a document. Saved documents are keyed by
// path: inodes don't survive atomic saves.
namespace identity {
QString key(const QString &filePath, const QUuid &documentId);
bool isUntitled(const QString &key);
QString canonicalPath(const QString &path);
QString digest(const QByteArray &data);
} // namespace identity

// Says which document a session folder belongs to and when it was last used.
struct IdentityRecord
{
    bool saved = false;
    QString lastKnownPath;
    QDateTime createdAt;
    QDateTime lastAccessedAt;

    static IdentityRecord make(const QString &filePath,
                               const QDateTime &now = QDateTime::currentDateTimeUtc());
    bool recordsPath(const QString &filePath) const;
    // Empty when it can't be told, such as on an unmounted drive.
    std::optional<bool> documentExists() const;
    QJsonObject toJson() const;
    static std::optional<IdentityRecord> fromJson(const QJsonObject &object);
};

struct RecoveryDraft
{
    QUuid documentId;
    QString filePath; // empty for an untitled document
    QString displayName;
    QString markdown;
    QDateTime updatedAt;
};

// Unsaved work, written while the user types and removed on save or discard.
class RecoveryStore
{
public:
    explicit RecoveryStore(const QString &root = recovery()) : m_root(root) {}

    bool save(const RecoveryDraft &draft, QString *error = nullptr) const;
    // Drops a draft that is older than the file it belongs to.
    std::optional<RecoveryDraft> draft(const QString &filePath, const QUuid &documentId) const;
    QList<RecoveryDraft> untitledDrafts() const; // newest first
    bool remove(const QString &filePath, const QUuid &documentId) const;
    QString draftPath(const QString &filePath, const QUuid &documentId) const;

    // `newPath` says where a document has gone, or nothing if it stays.
    // `modified` is when it was last written to before it went, if not as the
    // file itself says.
    void relocate(const std::function<std::optional<QString>(const QString &)> &newPath,
                  const std::function<QString(const QString &)> &rewritten, const QDateTime &modified) const;

    static std::optional<RecoveryDraft> read(const QString &path);

private:
    QString m_root;
};

// Settings that apply to one document only, keyed by its path.
class MetadataStore
{
public:
    explicit MetadataStore(const QString &path = documentMetadata()) : m_path(path) {}

    QJsonObject metadata(const QString &filePath) const;
    bool save(const QJsonObject &metadata, const QString &filePath) const;
    bool migrate(const QString &oldPath, const QString &newPath) const;
    bool relocate(const std::function<std::optional<QString>(const QString &)> &newPath) const;
    // Removes records last used before the cutoff, or whose file is gone.
    int prune(const QDateTime &cutoff, bool missingFiles, const QSet<QString> &livePaths,
              bool *failed = nullptr) const;

private:
    QString m_path;
};

struct UsageCategory
{
    QString id;
    QString title;
    qint64 bytes = 0;
};

struct Usage
{
    QList<UsageCategory> categories;
    int documentCount = 0;
    qint64 total() const;
};

// Walks every storage folder. Safe to call off the UI thread.
Usage measureUsage();

struct MaintenanceContext
{
    QDateTime retentionCutoff; // invalid: keep data forever
    bool deletesDataForMissingFiles = false;
    // Open documents. Their data is never touched.
    QSet<QString> liveIdentities;
    QSet<QString> liveDrafts;
    QSet<QString> livePaths;
    QSet<QString> liveStagingDirectories;
};

struct MaintenanceResult
{
    int removedSessions = 0;
    int removedDrafts = 0;
    int removedMetadataRecords = 0;
    int removedStagingDirectories = 0;
    bool hadFailures = false;

    bool removedAnything() const
    {
        return removedSessions + removedDrafts + removedMetadataRecords
                   + removedStagingDirectories
            > 0;
    }
};

// Deletes data nothing can reach any more. Safe to call off the UI thread.
MaintenanceResult runMaintenance(const MaintenanceContext &context);

// The user's cleanup choices.
struct CleanupPreferences
{
    int retentionDays = 0; // 0: never
    bool deletesDataForMissingFiles = false;
    QDateTime lastSweep;

    static QList<int> retentionChoices() { return {0, 30, 60, 90, 120, 365}; }
    static CleanupPreferences load();
    void save() const;
    static void noteSweep(); // a cleanup finished now
    QDateTime cutoff(const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
};

} // namespace storage
