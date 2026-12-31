#include "Settings.h"

#include "SecretStore.h"

#include <QJsonDocument>
#include <QSettings>

namespace ai {

namespace {

const QString kConfigurations = QStringLiteral("assistant/configurations");
const QString kSelected = QStringLiteral("assistant/selectedId");
const QString kDefault = QStringLiteral("assistant/activeId");
const QString kFavorites = QStringLiteral("assistant/favoriteModels");
const QString kOverrides = QStringLiteral("assistant/contextOverrides");
const QString kEnabled = QStringLiteral("assistant/enabled");
const QString kConsent = QStringLiteral("assistant/privacyConsent");
const QString kMetadataNotice = QStringLiteral("assistant/metadataNoticeShown");

QByteArray stored(const QString &key) { return QSettings().value(key).toString().toUtf8(); }

void store(const QString &key, const QJsonDocument &document)
{
    QSettings().setValue(key, QString::fromUtf8(document.toJson(QJsonDocument::Compact)));
}

// Values older releases saved that the provider no longer accepts.
Configuration migrated(Configuration configuration)
{
    if (configuration.provider == ProviderKind::Gemini) {
        if (configuration.endpoint.trimmed().endsWith(QLatin1String("/v1beta/openai/chat/completions")))
            configuration.endpoint.clear();
        if (configuration.model.startsWith(QLatin1String("models/")))
            configuration.model.remove(0, 7);
    } else if (configuration.provider == ProviderKind::Anthropic
               && (configuration.model == QLatin1String("claude-3-7-sonnet-latest")
                   || configuration.model == QLatin1String("claude-opus-4.7"))) {
        configuration.model = QStringLiteral("claude-opus-4-7");
    }
    return configuration.normalized();
}

} // namespace

Settings::Settings(SecretStore *secrets, ModelCatalog *catalog, ChatClient *client, QObject *parent)
    : QObject(parent), m_secrets(secrets), m_catalog(catalog ? catalog : new ModelCatalog(this)),
      m_client(client ? client : new ChatClient(this))
{
    const QSettings settings;
    m_enabled = settings.value(kEnabled, true).toBool();
    m_consent = m_enabled && settings.value(kConsent, false).toBool();
    for (const QJsonValue &value : QJsonDocument::fromJson(stored(kConfigurations)).array())
        m_configurations.append(migrated(configurationFromJson(value.toObject())));
    if (m_configurations.isEmpty()) {
        for (const ProviderInfo &info : providers())
            m_configurations.append(Configuration::preset(info.kind));
        saveConfigurations(); // so their IDs, and the keys stored under them, last
    }
    m_defaultId = settings.value(kDefault).toString();
    if (indexOf(m_defaultId) < 0)
        m_defaultId = m_configurations.first().id;
    m_selectedId = settings.value(kSelected).toString();
    if (indexOf(m_selectedId) < 0)
        m_selectedId = m_defaultId;

    const QJsonObject favorites = QJsonDocument::fromJson(stored(kFavorites)).object();
    for (auto it = favorites.begin(); it != favorites.end(); ++it)
        for (const QJsonValue &model : it.value().toArray())
            m_favorites[it.key()].insert(model.toString());
    const QJsonObject overrides = QJsonDocument::fromJson(stored(kOverrides)).object();
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        const QJsonObject models = it.value().toObject();
        for (auto model = models.begin(); model != models.end(); ++model)
            m_overrides[it.key()][model.key()] = model.value().toInt();
    }

    connect(m_client, &ChatClient::finished, this, [this] {
        if (const Configuration *configuration = find(m_testingId)) {
            const QString model = configuration->resolvedModel();
            setStatus(std::exchange(m_testingId, {}), ConnectionStatus::Succeeded, model);
        }
    });
    connect(m_client, &ChatClient::failed, this, [this](const QString &error) {
        if (!m_testingId.isEmpty())
            setStatus(std::exchange(m_testingId, {}), ConnectionStatus::Failed, error);
    });
}

void Settings::setEnabled(bool enabled)
{
    if (enabled == m_enabled)
        return;
    m_enabled = enabled;
    QSettings().setValue(kEnabled, enabled);
    if (!enabled) {
        m_consent = false;
        QSettings().setValue(kConsent, false);
        cancelTest();
    }
    emit changed();
}

void Settings::setConsent(bool consent)
{
    m_consent = consent;
    QSettings().setValue(kConsent, consent);
    emit changed();
}

int Settings::indexOf(const QString &id) const
{
    for (int i = 0; i < m_configurations.size(); ++i)
        if (m_configurations[i].id == id)
            return i;
    return -1;
}

const Configuration *Settings::find(const QString &id) const
{
    const int index = indexOf(id);
    return index < 0 ? nullptr : &m_configurations[index];
}

Configuration Settings::selected() const { return m_configurations[indexOf(m_selectedId)]; }
Configuration Settings::defaultConfiguration() const { return m_configurations[indexOf(m_defaultId)]; }

void Settings::select(const QString &id)
{
    if (id == m_selectedId || indexOf(id) < 0)
        return;
    cancelTest();
    m_selectedId = id;
    QSettings().setValue(kSelected, id);
    m_error.clear();
    if (m_keys.value(id).isEmpty())
        m_keys.remove(id); // a keyring that was locked may be open now
    apiKey(id);
    resetCatalogState();
    emit changed();
}

QString Settings::addProvider(ProviderKind provider)
{
    const QString name = providerInfo(provider).displayName;
    int count = 1;
    for (const Configuration &configuration : std::as_const(m_configurations))
        count += configuration.provider == provider;
    const Configuration configuration = Configuration::preset(
        provider, count == 1 ? name : QStringLiteral("%1 %2").arg(name).arg(count));
    m_configurations.append(configuration);
    saveConfigurations();
    select(configuration.id);
    return configuration.id;
}

void Settings::update(const Configuration &configuration)
{
    const int index = indexOf(configuration.id);
    if (index < 0 || m_configurations[index] == configuration)
        return;
    const bool endpointChanged =
        m_configurations[index].resolvedEndpoint() != configuration.resolvedEndpoint();
    m_configurations[index] = configuration;
    if (endpointChanged)
        m_configurations[index].allowInsecureHTTP = false; // allowed for one address only
    saveConfigurations();
    if (configuration.id == m_testingId)
        cancelTest();
    m_statuses.remove(configuration.id);
    if (endpointChanged) {
        forgetModelList(configuration.id);
        if (configuration.id == m_selectedId)
            resetCatalogState();
    }
    emit changed();
}

void Settings::remove(const QString &id)
{
    const int index = indexOf(id);
    if (index < 0 || m_configurations.size() < 2)
        return;
    // The key goes first: a profile that is gone would leave it unreachable.
    if (!m_secrets->setAPIKey(id, {})) {
        m_error = m_secrets->lastError();
        emit changed();
        return;
    }
    m_error.clear();
    if (id == m_testingId)
        cancelTest();
    m_configurations.removeAt(index);
    m_keys.remove(id);
    m_favorites.remove(id);
    m_overrides.remove(id);
    m_statuses.remove(id);
    m_models.remove(id);
    m_modelsCheckedAt.remove(id);
    m_staleLists.remove(id);
    m_catalog->forgetModels(id);
    saveConfigurations();
    saveFavorites();
    saveOverrides();
    const QString neighbour = m_configurations[qMin(index, int(m_configurations.size()) - 1)].id;
    if (m_defaultId == id) {
        m_defaultId = neighbour;
        QSettings().setValue(kDefault, m_defaultId);
    }
    if (m_selectedId == id)
        select(neighbour);
    else
        emit changed();
}

void Settings::resetSelected()
{
    const Configuration current = selected();
    Configuration reset = Configuration::preset(current.provider, current.name);
    reset.id = current.id;
    reset.name = current.name;
    forgetModelList(reset.id);
    update(reset);
}

void Settings::makeSelectedDefault()
{
    m_defaultId = m_selectedId;
    QSettings().setValue(kDefault, m_defaultId);
    emit changed();
}

void Settings::selectModel(const QString &model)
{
    Configuration configuration = selected();
    configuration.model = model == providerInfo(configuration.provider).defaultModel ? QString() : model;
    update(configuration);
}

QString Settings::apiKey(const QString &id) const
{
    const auto known = m_keys.constFind(id);
    if (known != m_keys.constEnd())
        return *known;
    const QString key = m_secrets->apiKey(id);
    // Say so when it couldn't be read; an empty field would look like a reset.
    if (key.isEmpty() && !m_secrets->lastError().isEmpty())
        m_error = m_secrets->lastError();
    m_keys[id] = key;
    return key;
}

void Settings::setAPIKey(const QString &key)
{
    if (key == apiKey(m_selectedId) && m_error.isEmpty())
        return;
    if (!m_secrets->setAPIKey(m_selectedId, key)) {
        m_error = m_secrets->lastError();
        emit changed();
        return;
    }
    m_error.clear();
    m_keys[m_selectedId] = key;
    cancelTest();
    m_statuses.remove(m_selectedId);
    forgetModelList(m_selectedId);
    resetCatalogState();
    emit changed();
}

bool Settings::isConfigured(const QString &id) const
{
    const Configuration *configuration = find(id);
    return configuration && configuration->validate(apiKey(id)) == Configuration::Problem::None;
}

bool Settings::isFavorite(const QString &model, const QString &id) const
{
    return m_favorites.value(id).contains(model);
}

void Settings::toggleFavorite(const QString &model, const QString &id)
{
    if (!m_favorites[id].remove(model))
        m_favorites[id].insert(model);
    saveFavorites();
    emit changed();
}

int Settings::contextOverride() const
{
    return m_overrides.value(m_selectedId).value(selected().resolvedModel());
}

void Settings::setContextOverride(int tokens)
{
    const QString model = selected().resolvedModel();
    if (tokens > 0)
        m_overrides[m_selectedId][model] = qBound(kMinimumContext, tokens, kMaximumContext);
    else
        m_overrides[m_selectedId].remove(model);
    saveOverrides();
    emit changed();
}

ContextResolution Settings::context(const Configuration &configuration) const
{
    return resolved(configuration).context;
}

int Settings::maxCompletionTokens(const Configuration &configuration) const
{
    return resolved(configuration).maxCompletionTokens;
}

std::optional<bool> Settings::supportsImageInput(const Configuration &configuration) const
{
    return resolved(configuration).supportsImageInput;
}

QString Settings::modelDisplayName(const Configuration &configuration) const
{
    const QString model = configuration.resolvedModel();
    for (const ModelDescriptor &descriptor : m_models.value(configuration.id))
        if (descriptor.id == model && !descriptor.displayName.isEmpty() && descriptor.displayName != model)
            return descriptor.displayName.section(QStringLiteral(": "), -1);
    return model.section(QLatin1Char('/'), -1, -1, QString::SectionSkipEmpty);
}

const Settings::Resolved &Settings::resolved(const Configuration &configuration) const
{
    const QString model = configuration.resolvedModel();
    const QString key = configuration.id + QLatin1Char('|')
        + providerInfo(configuration.provider).id + QLatin1Char('|') + model;
    const auto known = m_resolved.constFind(key);
    if (known != m_resolved.constEnd())
        return *known;

    std::optional<ModelDescriptor> listed;
    for (const ModelDescriptor &descriptor : m_models.value(configuration.id)) {
        if (descriptor.id == model) {
            listed = descriptor;
            break;
        }
    }
    const bool catalogued = listed && listed->source != ModelDescriptor::Fallback;
    std::optional<ModelDescriptor> match;
    if (!catalogued || listed->maxCompletionTokens < 0 || !listed->supportsImageInput())
        match = ModelCatalog::bestMatch(model, configuration.provider, m_metadata.models);

    Resolved result;
    if (const int tokens = m_overrides.value(configuration.id).value(model); tokens > 0)
        result.context = {tokens, ContextResolution::UserOverride};
    else if (catalogued)
        result.context = {listed->contextLength, ContextResolution::Catalog};
    else if (match)
        result.context = {match->contextLength, ContextResolution::Matched};
    int limit = kDefaultMaxCompletionTokens;
    if (listed && listed->maxCompletionTokens > 0)
        limit = listed->maxCompletionTokens;
    else if (match && match->maxCompletionTokens > 0)
        limit = match->maxCompletionTokens;
    result.maxCompletionTokens = qMin(limit, qMax(1'024, result.context.tokens / 4));
    if (listed)
        result.supportsImageInput = listed->supportsImageInput();
    if (!result.supportsImageInput && match)
        result.supportsImageInput = match->supportsImageInput();
    return *m_resolved.insert(key, result);
}

void Settings::setStatus(const QString &id, ConnectionStatus::State state, const QString &detail)
{
    m_statuses[id] = {state, detail};
    emit changed();
}

void Settings::cancelTest()
{
    ++m_testRequest;
    if (m_testingId.isEmpty())
        return;
    m_statuses.remove(std::exchange(m_testingId, {}));
    m_client->cancel();
}

void Settings::testConnection()
{
    cancelTest();
    const QString id = m_selectedId;
    const Configuration configuration = selected();
    QString error;
    const Configuration::Problem problem = configuration.validate(apiKey(id), &error);
    if (problem != Configuration::Problem::None && problem != Configuration::Problem::MissingModel) {
        setStatus(id, ConnectionStatus::Failed, error);
        return;
    }
    m_testingId = id;
    setStatus(id, ConnectionStatus::Testing);
    if (problem == Configuration::Problem::None) {
        sendTest(id);
        return;
    }
    // Only a model is missing, so take the first one on offer.
    const int request = m_testRequest;
    listModels(configuration, [this, id, request, error] {
        if (request != m_testRequest)
            return;
        if (id == m_selectedId)
            m_catalogState = CatalogState::Loaded;
        selectFirstModelIfUnset(id);
        if (find(id)->resolvedModel().isEmpty()) {
            m_testingId.clear();
            setStatus(id, ConnectionStatus::Failed, error);
            return;
        }
        sendTest(id);
    });
}

void Settings::sendTest(const QString &id)
{
    m_client->send(*find(id), apiKey(id), {{QStringLiteral("user"), QStringLiteral("Reply with OK.")}}, 256);
}

// Loads one profile's list against the current metadata.
void Settings::listModels(const Configuration &configuration, std::function<void()> done)
{
    const QString id = configuration.id;
    m_catalog->models(configuration, apiKey(id), m_metadata.models, m_staleLists.contains(id),
                      [this, configuration, done](const QList<ModelDescriptor> &models) {
                          const QString id = configuration.id;
                          const Configuration *current = find(id);
                          // Dropped when the profile was removed or moved meanwhile.
                          if (current && current->resolvedEndpoint() == configuration.resolvedEndpoint()) {
                              m_staleLists.remove(id);
                              m_models[id] = models;
                              m_modelsCheckedAt[id] = QDateTime::currentDateTimeUtc();
                              m_resolved.clear();
                          }
                          done();
                      });
}

bool Settings::selectFirstModelIfUnset(const QString &id)
{
    const int index = indexOf(id);
    if (index < 0 || !m_configurations[index].resolvedModel().isEmpty())
        return false;
    for (const ModelDescriptor &model : m_models.value(id)) {
        if (!model.id.trimmed().isEmpty()) {
            m_configurations[index].model = model.id;
            saveConfigurations();
            return true;
        }
    }
    return false;
}

void Settings::loadCatalog(bool force, bool refreshIfStale)
{
    const bool busy = m_catalogState == CatalogState::Loading;
    if (!force && !refreshIfStale && (busy || m_catalogState == CatalogState::Loaded))
        return;
    if (!force && m_models.contains(m_selectedId)) {
        m_catalogState = CatalogState::Loaded;
        if (!refreshIfStale) {
            emit changed();
            return;
        }
    }
    if (!force && m_metadataState == MetadataState::Refreshing)
        return;

    const int request = ++m_catalogRequest;
    const Configuration configuration = selected();
    if (m_catalogState != CatalogState::Loaded)
        m_catalogState = CatalogState::Loading;
    if (const auto snapshot = m_catalog->snapshot()) {
        m_metadata = *snapshot;
        m_resolved.clear();
    }
    if (force)
        m_staleLists.insert(configuration.id);

    const auto list = [this, request, configuration] {
        listModels(configuration, [this, request, configuration] {
            if (request != m_catalogRequest)
                return;
            if (selectFirstModelIfUnset(configuration.id) && configuration.id != m_testingId)
                m_statuses.remove(configuration.id);
            m_catalogState =
                m_models.contains(configuration.id) ? CatalogState::Loaded : CatalogState::Failed;
            emit changed();
        });
    };
    if (!force && !(refreshIfStale && m_metadata.isStale())) {
        if (refreshIfStale)
            m_metadataState = MetadataState::Succeeded;
        emit changed();
        list();
        return;
    }
    m_metadataState = MetadataState::Refreshing;
    emit changed();
    m_catalog->refreshMetadata(
        [this, request, list](const std::optional<MetadataSnapshot> &snapshot, const QString &error) {
            if (snapshot) {
                m_metadata = *snapshot;
                // Every list was completed from the old metadata.
                m_models.clear();
                m_resolved.clear();
            }
            m_metadataState = snapshot ? MetadataState::Succeeded : MetadataState::Failed;
            m_metadataError = error;
            emit changed();
            if (request == m_catalogRequest)
                list();
        });
}

void Settings::ensureModelMetadata(const Configuration &configuration, std::function<void()> done,
                                   const QDateTime &now)
{
    const QString id = configuration.id;
    const auto fresh = [now](const QDateTime &date) {
        return date.isValid() && date <= now && date.secsTo(now) < MetadataSnapshot::kFreshSeconds;
    };
    const bool freshList = m_models.contains(id) && fresh(m_modelsCheckedAt.value(id)) && !m_staleLists.contains(id);
    if (freshList && fresh(m_metadata.generatedAt)) {
        done();
        return;
    }
    if (const auto snapshot = m_catalog->snapshot()) {
        m_metadata = *snapshot;
        m_resolved.clear();
    }
    const auto list = [this, configuration, now, done] {
        listModels(configuration, [this, configuration, now, done] {
            if (m_modelsCheckedAt.contains(configuration.id))
                m_modelsCheckedAt[configuration.id] = now;
            if (selectFirstModelIfUnset(configuration.id) && configuration.id != m_testingId)
                m_statuses.remove(configuration.id);
            if (configuration.id == m_selectedId && m_catalogState == CatalogState::Idle
                && m_models.contains(configuration.id))
                m_catalogState = CatalogState::Loaded;
            emit changed();
            done();
        });
    };
    if (!m_metadata.isStale(now)) {
        if (freshList)
            done();
        else
            list();
        return;
    }
    m_catalog->refreshMetadata(
        [this, list, freshList, done](const std::optional<MetadataSnapshot> &snapshot, const QString &) {
            if (snapshot) {
                m_metadata = *snapshot;
                m_models.clear();
                m_modelsCheckedAt.clear();
                m_resolved.clear();
            } else if (freshList) {
                done(); // offline: what we have still works
                return;
            }
            list();
        });
}

bool Settings::shouldShowMetadataNotice() const
{
    return !QSettings().value(kMetadataNotice, false).toBool();
}

void Settings::markMetadataNoticeShown()
{
    QSettings().setValue(kMetadataNotice, true);
}

void Settings::forgetModelList(const QString &id)
{
    m_models.remove(id);
    m_modelsCheckedAt.remove(id);
    m_staleLists.insert(id);
    m_resolved.clear();
}

void Settings::resetCatalogState()
{
    ++m_catalogRequest;
    m_catalogState = CatalogState::Idle;
}

void Settings::saveConfigurations()
{
    QJsonArray array;
    for (const Configuration &configuration : std::as_const(m_configurations))
        array.append(configurationToJson(configuration.normalized()));
    store(kConfigurations, QJsonDocument(array));
}

void Settings::saveFavorites()
{
    QJsonObject object;
    for (auto it = m_favorites.cbegin(); it != m_favorites.cend(); ++it)
        object[it.key()] = QJsonArray::fromStringList(QStringList(it->begin(), it->end()));
    store(kFavorites, QJsonDocument(object));
}

void Settings::saveOverrides()
{
    m_resolved.clear();
    QJsonObject object;
    for (auto it = m_overrides.cbegin(); it != m_overrides.cend(); ++it) {
        QJsonObject models;
        for (auto model = it->cbegin(); model != it->cend(); ++model)
            models[model.key()] = model.value();
        object[it.key()] = models;
    }
    store(kOverrides, QJsonDocument(object));
}

} // namespace ai
