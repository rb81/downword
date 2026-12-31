#include "ModelCatalog.h"

#include "storage/Storage.h"

#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace ai {

namespace {

const char *const kSourceNames[] = {"fallback", "openRouter", "normalized", "manual", "native"};
const char kOpenRouterModels[] = "https://openrouter.ai/api/v1/models";

int positive(const QJsonValue &value) { return value.toInt() > 0 ? value.toInt() : -1; }

QStringList strings(const QJsonArray &array)
{
    QStringList result;
    for (const QJsonValue &value : array)
        result.append(value.toString());
    return result;
}

QJsonArray modelsToJson(const QList<ModelDescriptor> &models)
{
    QJsonArray array;
    for (const ModelDescriptor &model : models)
        array.append(modelToJson(model));
    return array;
}

QList<ModelDescriptor> modelsFromJson(const QJsonArray &array)
{
    QList<ModelDescriptor> models;
    for (const QJsonValue &value : array)
        models.append(modelFromJson(value.toObject()));
    return models;
}

std::optional<MetadataSnapshot> readSnapshot(const QString &path)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    MetadataSnapshot snapshot{storage::fromISO(object["generatedAt"].toString()),
                              object["source"].toString(), modelsFromJson(object["models"].toArray())};
    if (object["schemaVersion"].toInt() != 1 || snapshot.models.isEmpty())
        return {};
    for (const ModelDescriptor &model : std::as_const(snapshot.models))
        if (model.contextLength <= 0)
            return {};
    return snapshot;
}

QString vendorPrefix(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::OpenAI:
        return QStringLiteral("openai/");
    case ProviderKind::Gemini:
        return QStringLiteral("google/");
    case ProviderKind::Anthropic:
        return QStringLiteral("anthropic/");
    default:
        return {};
    }
}

// What to offer when the provider's own list can't be loaded.
QList<ModelDescriptor> fallbackModels(const Configuration &configuration,
                                      const QList<ModelDescriptor> &metadata)
{
    const QString prefix = vendorPrefix(configuration.provider);
    QList<ModelDescriptor> result;
    if (prefix.isEmpty()) {
        const QString model = configuration.resolvedModel();
        if (!model.isEmpty())
            result.append(ModelCatalog::enrich({model, model}, configuration.provider, metadata));
        return result;
    }
    for (ModelDescriptor model : metadata) {
        if (!model.id.startsWith(prefix))
            continue;
        model.canonicalSlug = model.id;
        model.id.remove(0, prefix.size());
        model.source = ModelDescriptor::OpenRouter;
        result.append(model);
    }
    return result;
}

} // namespace

std::optional<bool> ModelDescriptor::supportsImageInput() const
{
    if (!inputModalities)
        return {};
    return inputModalities->contains(QLatin1String("image"), Qt::CaseInsensitive);
}

QJsonObject modelToJson(const ModelDescriptor &model)
{
    QJsonObject object{{"id", model.id},
                       {"displayName", model.displayName},
                       {"contextLength", model.contextLength},
                       {"metadataSource", QLatin1String(kSourceNames[model.source])}};
    if (!model.canonicalSlug.isEmpty())
        object["canonicalSlug"] = model.canonicalSlug;
    if (model.maxCompletionTokens > 0)
        object["maxCompletionTokens"] = model.maxCompletionTokens;
    if (model.inputModalities)
        object["inputModalities"] = QJsonArray::fromStringList(*model.inputModalities);
    return object;
}

ModelDescriptor modelFromJson(const QJsonObject &object)
{
    ModelDescriptor model{object["id"].toString(), object["displayName"].toString(),
                          object["canonicalSlug"].toString(), object["contextLength"].toInt(),
                          positive(object["maxCompletionTokens"])};
    if (object["inputModalities"].isArray())
        model.inputModalities = strings(object["inputModalities"].toArray());
    const QString source = object["metadataSource"].toString();
    for (int i = 0; i < int(std::size(kSourceNames)); ++i)
        if (source == QLatin1String(kSourceNames[i]))
            model.source = ModelDescriptor::Source(i);
    return model;
}

bool MetadataSnapshot::isStale(const QDateTime &now) const
{
    return generatedAt.secsTo(now) >= kFreshSeconds;
}

ModelCatalog::ModelCatalog(QObject *parent)
    : QObject(parent), m_bundledPath(QStringLiteral(":/ai/openrouter-models.json"))
{
    m_fetch = [this](const Request &request, std::function<void(const Response &)> done) {
        if (!m_network)
            m_network = new QNetworkAccessManager(this);
        QNetworkRequest network(request.url);
        network.setTransferTimeout(30'000);
        // Following a redirect could hand the key to another host.
        network.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::SameOriginRedirectPolicy);
        network.setRawHeader("Accept", "application/json");
        for (const auto &[name, value] : request.headers)
            network.setRawHeader(name, value);
        QNetworkReply *reply = m_network->get(network);
        connect(reply, &QNetworkReply::finished, this, [reply, done] {
            reply->deleteLater();
            done({reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll(),
                  reply->error() == QNetworkReply::NoError ? QString() : reply->errorString()});
        });
    };
}

QString ModelCatalog::snapshotPath()
{
    return storage::aiMetadata() + QStringLiteral("/openrouter-models.json");
}

QString ModelCatalog::cachePath(const QString &configurationId)
{
    // Only an ID we generated may become part of a path.
    const QUuid id(configurationId);
    return id.isNull() ? QString()
                       : storage::aiMetadata() + QStringLiteral("/provider-models/")
            + id.toString(QUuid::WithoutBraces) + QStringLiteral(".json");
}

std::optional<MetadataSnapshot> ModelCatalog::snapshot() const
{
    std::optional<MetadataSnapshot> older = readSnapshot(m_bundledPath);
    std::optional<MetadataSnapshot> newer = readSnapshot(snapshotPath());
    if (!older || !newer)
        return older ? older : newer;
    if (older->generatedAt > newer->generatedAt)
        std::swap(older, newer);
    QMap<QString, ModelDescriptor> models;
    for (const QList<ModelDescriptor> &list : {older->models, newer->models})
        for (const ModelDescriptor &model : list)
            models[model.id] = model;
    newer->models = models.values();
    return newer;
}

void ModelCatalog::refreshMetadata(SnapshotCallback done)
{
    fetchPage(QUrl(QLatin1String(kOpenRouterModels)), {}, std::move(done));
}

void ModelCatalog::fetchPage(const QUrl &url, QList<ModelDescriptor> models, SnapshotCallback done)
{
    m_fetch({url, {}, {}}, [this, url, models, done](const Response &response) mutable {
        const QString invalid = tr("The model information that arrived isn't valid.");
        if (response.status < 200 || response.status >= 300) {
            done({}, response.status == 0 ? response.error
                                          : tr("The model catalog answered with HTTP %1.").arg(response.status));
            return;
        }
        const QJsonObject page = QJsonDocument::fromJson(response.body).object();
        if (!page["data"].isArray()) {
            done({}, invalid);
            return;
        }
        for (const QJsonValue &value : page["data"].toArray()) {
            const QJsonObject entry = value.toObject();
            if (entry["id"].toString().isEmpty() || entry["context_length"].toInt() <= 0)
                continue;
            ModelDescriptor model{entry["id"].toString(), entry["name"].toString(),
                                  entry["canonical_slug"].toString(), entry["context_length"].toInt(),
                                  positive(entry["top_provider"]["max_completion_tokens"])};
            const QJsonValue modalities = entry["architecture"]["input_modalities"];
            if (modalities.isArray())
                model.inputModalities = strings(modalities.toArray());
            model.source = ModelDescriptor::OpenRouter;
            models.append(model);
        }
        const QString next = page["links"]["next"].toString();
        if (!next.isEmpty()) {
            const QUrl resolved = url.resolved(QUrl(next));
            if (resolved.scheme() != QLatin1String("https") || resolved.host() != QLatin1String("openrouter.ai")
                || resolved == url) {
                done({}, tr("The model catalog returned an unsafe page address."));
                return;
            }
            fetchPage(resolved, models, done);
            return;
        }
        QMap<QString, ModelDescriptor> unique;
        for (const ModelDescriptor &model : std::as_const(models))
            unique[model.id] = model;
        if (unique.isEmpty()) {
            done({}, invalid);
            return;
        }
        const MetadataSnapshot snapshot{QDateTime::currentDateTimeUtc(), QLatin1String(kOpenRouterModels),
                                        unique.values()};
        QString error;
        if (!storage::writeFile(snapshotPath(),
                                QJsonDocument(QJsonObject{{"schemaVersion", 1},
                                                          {"generatedAt", storage::toISO(snapshot.generatedAt)},
                                                          {"source", snapshot.source},
                                                          {"models", modelsToJson(snapshot.models)}})
                                    .toJson(),
                                &error)) {
            done({}, error);
            return;
        }
        done(snapshot, {});
    });
}

std::optional<QList<ModelDescriptor>> ModelCatalog::cachedModels(const Configuration &configuration) const
{
    QByteArray data;
    if (!storage::readFile(cachePath(configuration.id), &data))
        return {};
    const QJsonObject entry = QJsonDocument::fromJson(data).object();
    const qint64 age =
        storage::fromISO(entry["fetchedAt"].toString()).secsTo(QDateTime::currentDateTimeUtc());
    if (entry["schemaVersion"].toInt() != 1 || entry["endpoint"].toString() != configuration.resolvedEndpoint()
        || age < 0 || age >= MetadataSnapshot::kFreshSeconds)
        return {};
    return modelsFromJson(entry["models"].toArray());
}

void ModelCatalog::cacheModels(const Configuration &configuration, const QList<ModelDescriptor> &models)
{
    // Best effort: without it the list is only fetched again.
    const QString path = cachePath(configuration.id);
    if (!path.isEmpty())
        storage::writeFile(path,
                           QJsonDocument(QJsonObject{{"schemaVersion", 1},
                                                     {"fetchedAt", storage::toISO(QDateTime::currentDateTimeUtc())},
                                                     {"endpoint", configuration.resolvedEndpoint()},
                                                     {"models", modelsToJson(models)}})
                               .toJson(QJsonDocument::Compact));
}

void ModelCatalog::forgetModels(const QString &configurationId)
{
    const QString path = cachePath(configurationId);
    if (!path.isEmpty())
        storage::removePath(path);
}

void ModelCatalog::models(const Configuration &configuration, const QString &apiKey,
                          const QList<ModelDescriptor> &metadata, bool forceRefresh, ModelsCallback done)
{
    if (configuration.provider == ProviderKind::OpenRouter) {
        done(metadata);
        return;
    }
    const auto complete = [kind = configuration.provider, metadata](const QList<ModelDescriptor> &native) {
        QList<ModelDescriptor> result;
        for (const ModelDescriptor &model : native)
            result.append(enrich(model, kind, metadata));
        std::stable_sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
            return a.displayName.compare(b.displayName, Qt::CaseInsensitive) < 0;
        });
        return result;
    };
    if (!forceRefresh) {
        if (const auto cached = cachedModels(configuration)) {
            done(complete(*cached));
            return;
        }
    }
    const QUrl url = configuration.modelListURL();
    if (url.isEmpty()) {
        done(fallbackModels(configuration, metadata));
        return;
    }
    m_fetch({url, requestHeaders(configuration, apiKey), {}},
            [this, configuration, metadata, complete, done](const Response &response) {
                if (response.status >= 200 && response.status < 300) {
                    if (const auto native = decodeModels(configuration.provider, response.body)) {
                        cacheModels(configuration, *native);
                        done(complete(*native));
                        return;
                    }
                }
                done(fallbackModels(configuration, metadata));
            });
}

std::optional<QList<ModelDescriptor>> ModelCatalog::decodeModels(ProviderKind kind, const QByteArray &body)
{
    const bool google = kind == ProviderKind::Gemini;
    const bool ollama = kind == ProviderKind::Ollama;
    const QJsonValue list = QJsonDocument::fromJson(body).object()[google || ollama ? "models" : "data"];
    if (!list.isArray())
        return {};
    QList<ModelDescriptor> models;
    for (const QJsonValue &value : list.toArray()) {
        const QJsonObject entry = value.toObject();
        ModelDescriptor model;
        model.id = entry[google || ollama ? "name" : "id"].toString();
        int context = -1;
        if (google) {
            if (entry["supportedGenerationMethods"].isArray()
                && !entry["supportedGenerationMethods"].toArray().contains(QStringLiteral("generateContent")))
                continue;
            if (model.id.startsWith(QLatin1String("models/")))
                model.id.remove(0, 7);
            model.displayName = entry["displayName"].toString();
            context = positive(entry["inputTokenLimit"]);
            model.maxCompletionTokens = positive(entry["outputTokenLimit"]);
        } else if (kind == ProviderKind::Anthropic) {
            model.displayName = entry["display_name"].toString();
            context = positive(entry["max_input_tokens"]);
            model.maxCompletionTokens = positive(entry["max_tokens"]);
            const QJsonValue image = entry["capabilities"]["image_input"];
            if (image.isObject())
                model.inputModalities = image["supported"].toBool() ? QStringList{"text", "image"}
                                                                    : QStringList{"text"};
        }
        if (model.id.isEmpty())
            continue;
        if (model.displayName.isEmpty())
            model.displayName = model.id;
        if (context > 0) {
            model.contextLength = context;
            model.source = ModelDescriptor::Native;
        }
        models.append(model);
    }
    return models;
}

ModelDescriptor ModelCatalog::enrich(const ModelDescriptor &native, ProviderKind kind,
                                     const QList<ModelDescriptor> &metadata)
{
    const std::optional<ModelDescriptor> match = bestMatch(native.id, kind, metadata);
    if (!match)
        return native;
    ModelDescriptor result = native;
    result.canonicalSlug = match->id;
    if (native.source != ModelDescriptor::Native) {
        result.contextLength = match->contextLength;
        result.source = match->source;
    }
    if (native.maxCompletionTokens < 0)
        result.maxCompletionTokens = match->maxCompletionTokens;
    if (!native.inputModalities)
        result.inputModalities = match->inputModalities;
    return result;
}

std::optional<ModelDescriptor> ModelCatalog::bestMatch(const QString &modelId, ProviderKind kind,
                                                       const QList<ModelDescriptor> &metadata)
{
    if (modelId.isEmpty())
        return {};
    const QString prefix = vendorPrefix(kind);
    const QString prefixed = prefix.isEmpty() ? modelId : prefix + modelId;
    const auto as = [](ModelDescriptor model, ModelDescriptor::Source source) {
        model.source = source;
        return model;
    };
    for (const ModelDescriptor &model : metadata)
        if (model.id == modelId || model.id == prefixed || model.canonicalSlug == modelId
            || model.canonicalSlug == prefixed)
            return as(model, ModelDescriptor::OpenRouter);

    // Dated and suffixed siblings share a prefix, so an equal signature wins
    // before prefixes are tried, and an ambiguous match counts as none.
    const QString signature = modelSignature(modelId);
    if (signature.isEmpty())
        return {};
    const ModelDescriptor *equal = nullptr, *similar = nullptr;
    int equalCount = 0, similarCount = 0;
    for (const ModelDescriptor &model : metadata) {
        const QString candidate = modelSignature(model.id);
        if (candidate.isEmpty())
            continue;
        if (candidate == signature) {
            equal = &model;
            ++equalCount;
        }
        if (candidate.startsWith(signature) || signature.startsWith(candidate)) {
            similar = &model;
            ++similarCount;
        }
    }
    if (equalCount == 1)
        return as(*equal, ModelDescriptor::Normalized);
    if (similarCount == 1)
        return as(*similar, ModelDescriptor::Normalized);
    return {};
}

QString ModelCatalog::modelSignature(const QString &id)
{
    static const QRegularExpression quantization(QStringLiteral("q[0-9]+_[a-z0-9]+$"));
    QString value = id.toLower().section(QLatin1Char('/'), -1, -1, QString::SectionSkipEmpty);
    value.remove(QLatin1String(":latest"));
    value.replace(QLatin1Char(':'), QLatin1Char('-'));
    for (const char *suffix : {"-instruct", "-chat", "-gguf"})
        if (value.endsWith(QLatin1String(suffix)))
            value.chop(int(qstrlen(suffix)));
    value.remove(quantization);
    value.removeIf([](QChar c) { return !c.isLetterOrNumber(); });
    return value;
}

} // namespace ai
