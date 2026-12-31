#pragma once

#include "ChatClient.h"
#include "ModelCatalog.h"

namespace ai {

class SecretStore;

struct ContextResolution
{
    // How sure we are of the number, so the UI can say so.
    enum Source { UserOverride, Catalog, Matched, Assumed };
    int tokens = 16'384;
    Source source = Assumed;
};

struct ConnectionStatus
{
    enum State { Untested, Testing, Succeeded, Failed };
    State state = Untested;
    QString detail; // the model that answered, or what went wrong
};

// The provider profiles, their keys and everything known about their models.
// The selected profile is the one open in Settings; the default one is what
// new chats use.
class Settings : public QObject
{
    Q_OBJECT
public:
    enum class CatalogState { Idle, Loading, Loaded, Failed };
    enum class MetadataState { Idle, Refreshing, Succeeded, Failed };

    static constexpr int kMinimumContext = 2'048;
    static constexpr int kMaximumContext = 2'000'000;

    // Neither is owned. A null catalog or client creates a private one.
    explicit Settings(SecretStore *secrets, ModelCatalog *catalog = nullptr, ChatClient *client = nullptr,
                      QObject *parent = nullptr);

    bool isEnabled() const { return m_enabled; }
    void setEnabled(bool enabled); // turning it off withdraws the consent
    bool hasConsent() const { return m_consent; }
    void setConsent(bool consent);

    const QList<Configuration> &configurations() const { return m_configurations; }
    const Configuration *find(const QString &id) const;
    QString selectedId() const { return m_selectedId; }
    QString defaultId() const { return m_defaultId; }
    Configuration selected() const;
    Configuration defaultConfiguration() const;

    void select(const QString &id);
    QString addProvider(ProviderKind provider); // selects it
    void update(const Configuration &configuration);
    void remove(const QString &id); // the last profile stays
    void resetSelected();           // keeps the name, key and model preferences
    void makeSelectedDefault();
    void selectModel(const QString &model);

    // Read from the secret store the first time it is needed.
    QString apiKey(const QString &id) const;
    void setAPIKey(const QString &key); // for the selected profile
    // True when nothing is missing, tested or not.
    bool isConfigured(const QString &id) const;
    QString errorMessage() const { return m_error; }

    bool isFavorite(const QString &model, const QString &id) const;
    void toggleFavorite(const QString &model, const QString &id);

    int contextOverride() const; // for the selected model, 0 when unset
    void setContextOverride(int tokens); // 0 clears it
    ContextResolution context(const Configuration &configuration) const;
    int maxCompletionTokens(const Configuration &configuration) const;
    // Empty when nobody published it: worth trying.
    std::optional<bool> supportsImageInput(const Configuration &configuration) const;
    // The catalog's name without its vendor, or the bare model ID.
    QString modelDisplayName(const Configuration &configuration) const;

    ConnectionStatus status(const QString &id) const { return m_statuses.value(id); }
    void testConnection();

    CatalogState catalogState() const { return m_catalogState; }
    QList<ModelDescriptor> models(const QString &id) const { return m_models.value(id); }
    void loadCatalog(bool force = false, bool refreshIfStale = false);
    // Run before a request, so its size limits are right. Always calls back.
    void ensureModelMetadata(const Configuration &configuration, std::function<void()> done,
                             const QDateTime &now = QDateTime::currentDateTimeUtc());

    MetadataState metadataState() const { return m_metadataState; }
    QString metadataError() const { return m_metadataError; }
    QDateTime metadataUpdatedAt() const { return m_metadata.generatedAt; }
    bool shouldShowMetadataNotice() const;
    void markMetadataNoticeShown();

signals:
    void changed();

private:
    struct Resolved
    {
        ContextResolution context;
        int maxCompletionTokens = kDefaultMaxCompletionTokens;
        std::optional<bool> supportsImageInput;
    };

    int indexOf(const QString &id) const;
    const Resolved &resolved(const Configuration &configuration) const;
    void listModels(const Configuration &configuration, std::function<void()> done);
    bool selectFirstModelIfUnset(const QString &id);
    void sendTest(const QString &id);
    void setStatus(const QString &id, ConnectionStatus::State state, const QString &detail = {});
    void cancelTest();
    void forgetModelList(const QString &id);
    void resetCatalogState();
    void saveConfigurations();
    void saveFavorites();
    void saveOverrides();

    SecretStore *m_secrets;
    ModelCatalog *m_catalog;
    ChatClient *m_client;
    bool m_enabled = true;
    bool m_consent = false;
    QList<Configuration> m_configurations;
    QString m_selectedId;
    QString m_defaultId;
    mutable QHash<QString, QString> m_keys;
    mutable QString m_error;
    QHash<QString, QSet<QString>> m_favorites;
    QHash<QString, QHash<QString, int>> m_overrides;
    QHash<QString, ConnectionStatus> m_statuses;
    QString m_testingId;
    int m_testRequest = 0;

    MetadataSnapshot m_metadata;
    QHash<QString, QList<ModelDescriptor>> m_models;
    QHash<QString, QDateTime> m_modelsCheckedAt;
    // Profiles whose stored list predates a change of key or endpoint.
    QSet<QString> m_staleLists;
    CatalogState m_catalogState = CatalogState::Idle;
    int m_catalogRequest = 0;
    MetadataState m_metadataState = MetadataState::Idle;
    QString m_metadataError;
    // Matching a model by name is slow; dropped whenever its inputs change.
    mutable QHash<QString, Resolved> m_resolved;
};

} // namespace ai
