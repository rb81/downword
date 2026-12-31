#pragma once

#include "Provider.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>
#include <optional>

class QNetworkAccessManager;

namespace ai {

struct ModelDescriptor
{
    // Where the context length came from.
    enum Source { Fallback, OpenRouter, Normalized, Manual, Native };

    QString id;
    QString displayName;
    QString canonicalSlug = {};
    int contextLength = 16'384;
    int maxCompletionTokens = -1;                 // -1: not published
    std::optional<QStringList> inputModalities = {}; // empty: not published
    Source source = Fallback;

    std::optional<bool> supportsImageInput() const;
    bool operator==(const ModelDescriptor &other) const = default;
};

QJsonObject modelToJson(const ModelDescriptor &model);
ModelDescriptor modelFromJson(const QJsonObject &object);

// Context lengths and capabilities for every model OpenRouter lists.
struct MetadataSnapshot
{
    QDateTime generatedAt;
    QString source;
    QList<ModelDescriptor> models;

    static constexpr qint64 kFreshSeconds = 24 * 60 * 60;
    bool isStale(const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
};

// The model lists shown in settings and the model picker. Lists published by
// a provider are kept for a day, then completed with OpenRouter's metadata.
class ModelCatalog : public QObject
{
    Q_OBJECT
public:
    struct Response
    {
        int status = 0; // 0: the request never got an answer
        QByteArray body;
        QString error;
    };
    using Fetch = std::function<void(const Request &request, std::function<void(const Response &)>)>;
    using SnapshotCallback = std::function<void(const std::optional<MetadataSnapshot> &, const QString &error)>;
    using ModelsCallback = std::function<void(const QList<ModelDescriptor> &)>;

    explicit ModelCatalog(QObject *parent = nullptr);

    // Test seams.
    void setFetch(Fetch fetch) { m_fetch = std::move(fetch); }
    void setBundledPath(const QString &path) { m_bundledPath = path; }

    // The shipped and downloaded metadata combined, so an old download never
    // hides a model added in a later release.
    std::optional<MetadataSnapshot> snapshot() const;
    void refreshMetadata(SnapshotCallback done);

    // Never fails: without a provider list it offers what the metadata knows.
    // Calls back at once when no request is needed.
    void models(const Configuration &configuration, const QString &apiKey,
                const QList<ModelDescriptor> &metadata, bool forceRefresh, ModelsCallback done);
    void forgetModels(const QString &configurationId);

    static std::optional<QList<ModelDescriptor>> decodeModels(ProviderKind kind, const QByteArray &body);
    static ModelDescriptor enrich(const ModelDescriptor &native, ProviderKind kind,
                                  const QList<ModelDescriptor> &metadata);
    static std::optional<ModelDescriptor> bestMatch(const QString &modelId, ProviderKind kind,
                                                    const QList<ModelDescriptor> &metadata);
    static QString modelSignature(const QString &id);

private:
    void fetchPage(const QUrl &url, QList<ModelDescriptor> models, SnapshotCallback done);
    std::optional<QList<ModelDescriptor>> cachedModels(const Configuration &configuration) const;
    void cacheModels(const Configuration &configuration, const QList<ModelDescriptor> &models);
    static QString cachePath(const QString &configurationId);
    static QString snapshotPath();

    QNetworkAccessManager *m_network = nullptr;
    Fetch m_fetch;
    QString m_bundledPath;
};

} // namespace ai
