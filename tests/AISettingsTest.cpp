#include "ai/ModelCatalog.h"
#include "ai/SecretStore.h"
#include "ai/Settings.h"
#include "storage/Storage.h"

#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace ai;

namespace {

class FailingStore : public EphemeralSecretStore
{
public:
    bool failWrites = false;
    bool setAPIKey(const QString &account, const QString &key) override
    {
        m_lastError.clear();
        if (!failWrites)
            return EphemeralSecretStore::setAPIKey(account, key);
        m_lastError = QStringLiteral("The keyring is locked.");
        return false;
    }
};

class ScriptedClient : public ChatClient
{
public:
    void stream(const Configuration &, const QString &, const QList<ChatMessage> &,
                const QList<ToolDefinition> &, int) override
    {
    }
};

ModelDescriptor openRouterModel(const QString &id, int context)
{
    ModelDescriptor model{id, id};
    model.contextLength = context;
    model.source = ModelDescriptor::OpenRouter;
    return model;
}

void writeSnapshot(const QString &path, const QDateTime &date, const QList<ModelDescriptor> &models)
{
    QJsonArray array;
    for (const ModelDescriptor &model : models)
        array.append(modelToJson(model));
    QVERIFY(storage::writeFile(path,
                               QJsonDocument(QJsonObject{{"schemaVersion", 1},
                                                         {"generatedAt", storage::toISO(date)},
                                                         {"source", "test"},
                                                         {"models", array}})
                                   .toJson()));
}

} // namespace

class AISettingsTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;
    FailingStore *m_secrets = nullptr;
    ModelCatalog *m_catalog = nullptr;
    QList<Request> m_requests;
    ModelCatalog::Response m_response;

    QString bundled() const { return m_directory.filePath("bundled.json"); }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DownwordTest");
        QCoreApplication::setApplicationName("AISettingsTest");
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_directory.filePath("config"));
    }

    void init()
    {
        QSettings().clear();
        QDir(m_directory.filePath("data")).removeRecursively();
        storage::setRoot(m_directory.filePath("data"));
        writeSnapshot(bundled(), QDateTime::currentDateTimeUtc(), {openRouterModel("openai/gpt-5-mini", 400'000)});
        m_secrets = new FailingStore;
        m_catalog = new ModelCatalog;
        m_catalog->setBundledPath(bundled());
        m_requests.clear();
        m_response = {200, R"({"data":[{"id":"zeta-model"},{"id":"alpha-model"}]})", {}};
        m_catalog->setFetch([this](const Request &request, auto done) {
            m_requests.append(request);
            done(m_response);
        });
    }

    void cleanup()
    {
        delete m_catalog;
        delete m_secrets;
        storage::setRoot({});
    }

    void bundledMetadataLoads()
    {
        const auto snapshot = ModelCatalog().snapshot();
        QVERIFY(snapshot);
        QVERIFY(snapshot->models.size() > 100);
        const auto match = ModelCatalog::bestMatch("qwen3:30b-a3b", ProviderKind::Ollama, snapshot->models);
        QVERIFY(match);
        QCOMPARE(match->id, "qwen/qwen3-30b-a3b");
        QCOMPARE(match->contextLength, 131'072);
        QCOMPARE(ModelCatalog::modelSignature("qwen-3.5:9b"), ModelCatalog::modelSignature("qwen/qwen3.5-9b"));
    }

    void downloadedMetadataNeverHidesBundledModels()
    {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        writeSnapshot(bundled(), now.addDays(-2),
                      {openRouterModel("a/new", 1000), openRouterModel("a/both", 1000)});
        writeSnapshot(storage::aiMetadata() + "/openrouter-models.json", now, {openRouterModel("a/both", 2000)});
        const auto snapshot = m_catalog->snapshot();
        QCOMPARE(snapshot->models.size(), 2);
        QCOMPARE(snapshot->models[0].contextLength, 2000);
        QVERIFY(!snapshot->isStale());
    }

    void metadataPagesStayOnOpenRouter()
    {
        m_response.body = R"({"data":[{"id":"a/b","name":"B","context_length":9000}],
                              "links":{"next":"https://evil.example/models"}})";
        QString failure;
        m_catalog->refreshMetadata([&](const auto &snapshot, const QString &error) {
            QVERIFY(!snapshot);
            failure = error;
        });
        QVERIFY(!failure.isEmpty());
        QCOMPARE(m_requests.size(), 1);
    }

    void nativeListsAreDecoded()
    {
        auto models = ModelCatalog::decodeModels(ProviderKind::Anthropic, R"({"data":[
            {"id":"claude","display_name":"Claude","max_input_tokens":200000,"max_tokens":64000,
             "capabilities":{"image_input":{"supported":true}}}, {"id":"plain"}]})");
        QCOMPARE(models->size(), 2);
        QCOMPARE(models->at(0).contextLength, 200'000);
        QCOMPARE(models->at(0).source, ModelDescriptor::Native);
        QCOMPARE(models->at(0).supportsImageInput(), std::optional<bool>(true));
        QCOMPARE(models->at(1).source, ModelDescriptor::Fallback);

        models = ModelCatalog::decodeModels(ProviderKind::Gemini, R"({"models":[
            {"name":"models/gemini","displayName":"Gemini","inputTokenLimit":1000000,"outputTokenLimit":8192,
             "supportedGenerationMethods":["generateContent"]},
            {"name":"models/embed","supportedGenerationMethods":["embedContent"]}]})");
        QCOMPARE(models->size(), 1);
        QCOMPARE(models->at(0).id, "gemini");
        QCOMPARE(models->at(0).maxCompletionTokens, 8192);

        models = ModelCatalog::decodeModels(ProviderKind::Ollama, R"({"models":[{"name":"qwen3:8b"}]})");
        QCOMPARE(models->at(0).id, "qwen3:8b");
        QVERIFY(!ModelCatalog::decodeModels(ProviderKind::OpenAI, "not json"));
    }

    void onlyRealListsAreCached()
    {
        Configuration cfg = Configuration::preset(ProviderKind::OpenAI);
        const QList<ModelDescriptor> metadata = m_catalog->snapshot()->models;
        QStringList ids;
        const auto load = [&](bool force = false) {
            m_catalog->models(cfg, "k", metadata, force, [&](const QList<ModelDescriptor> &models) {
                ids.clear();
                for (const ModelDescriptor &model : models)
                    ids << model.id;
            });
        };
        m_response = {500, {}, {}};
        load();
        QCOMPARE(ids, QStringList{"gpt-5-mini"});
        m_response = {200, R"({"data":[{"id":"zeta"},{"id":"alpha"}]})", {}};
        load();
        load();
        QCOMPARE(ids, (QStringList{"alpha", "zeta"}));
        QCOMPARE(m_requests.size(), 2);
        load(true);
        QCOMPARE(m_requests.size(), 3);
        cfg.endpoint = "https://example.test/v1/chat/completions";
        load();
        QCOMPARE(m_requests.size(), 4);
    }

    void profilesPersist()
    {
        QString added, original;
        {
            Settings settings(m_secrets, m_catalog);
            QCOMPARE(settings.configurations().size(), providers().size());
            original = settings.defaultId();
            added = settings.addProvider(ProviderKind::OpenAI);
            QCOMPARE(settings.selected().name, "OpenAI 2");
            QCOMPARE(settings.selectedId(), added);
            QCOMPARE(settings.defaultId(), original);
            Configuration cfg = settings.selected();
            cfg.name = "Work";
            settings.update(cfg);
            settings.selectModel("gpt-5");
            settings.toggleFavorite("gpt-5", added);
            settings.setContextOverride(100);
            settings.makeSelectedDefault();
            settings.select(original);
        }
        Settings settings(m_secrets, m_catalog);
        QCOMPARE(settings.selectedId(), original);
        QCOMPARE(settings.defaultId(), added);
        QCOMPARE(settings.defaultConfiguration().displayName(), "Work");
        QCOMPARE(settings.defaultConfiguration().resolvedModel(), "gpt-5");
        QVERIFY(settings.isFavorite("gpt-5", added) && !settings.isFavorite("gpt-5", original));
        QCOMPARE(settings.context(settings.defaultConfiguration()).tokens, 2'048);
        QCOMPARE(settings.context(settings.defaultConfiguration()).source, ContextResolution::UserOverride);
    }

    void oldValuesAreMigrated()
    {
        Configuration gemini = Configuration::preset(ProviderKind::Gemini);
        gemini.endpoint = "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions";
        gemini.model = "models/gemini-x";
        Configuration claude = Configuration::preset(ProviderKind::Anthropic);
        claude.model = "claude-opus-4.7";
        QSettings().setValue("assistant/configurations",
                             QString::fromUtf8(QJsonDocument(QJsonArray{configurationToJson(gemini),
                                                                        configurationToJson(claude)})
                                                   .toJson()));
        const Settings settings(m_secrets, m_catalog);
        QVERIFY(settings.configurations()[0].endpoint.isEmpty());
        QCOMPARE(settings.configurations()[0].model, "gemini-x");
        QCOMPARE(settings.configurations()[1].resolvedModel(), "claude-opus-4-7");
    }

    void keysAreSeparateAndSurviveFailedWrites()
    {
        Settings settings(m_secrets, m_catalog);
        const QString first = settings.selectedId();
        settings.setAPIKey("first-key");
        const QString second = settings.addProvider(ProviderKind::OpenAI);
        QVERIFY(settings.apiKey(second).isEmpty());
        settings.setAPIKey("second-key");
        QCOMPARE(settings.apiKey(first), "first-key");
        for (const QString &replacement : {QStringLiteral("third-key"), QString()}) {
            const QString previous = settings.apiKey(second);
            m_secrets->failWrites = true;
            settings.setAPIKey(replacement);
            QVERIFY(!settings.errorMessage().isEmpty());
            QCOMPARE(settings.apiKey(second), previous);
            m_secrets->failWrites = false;
            settings.setAPIKey(replacement);
            QVERIFY(settings.errorMessage().isEmpty());
            QCOMPARE(Settings(m_secrets, m_catalog).apiKey(second), replacement);
        }
    }

    void failedDeletionKeepsTheProfile()
    {
        Settings settings(m_secrets, m_catalog);
        const QString id = settings.addProvider(ProviderKind::OpenAI);
        settings.makeSelectedDefault();
        settings.setAPIKey("saved");
        settings.toggleFavorite("m", id);
        const qsizetype count = settings.configurations().size();
        m_secrets->failWrites = true;
        settings.remove(id);
        QVERIFY(!settings.errorMessage().isEmpty());
        QCOMPARE(settings.configurations().size(), count);
        QCOMPARE(settings.defaultId(), id);
        QVERIFY(settings.isFavorite("m", id));

        m_secrets->failWrites = false;
        settings.remove(id);
        QVERIFY(settings.errorMessage().isEmpty());
        QCOMPARE(settings.configurations().size(), count - 1);
        QCOMPARE(settings.selectedId(), settings.configurations().last().id);
        QCOMPARE(settings.defaultId(), settings.selectedId());
        QVERIFY(m_secrets->apiKey(id).isEmpty());

        while (settings.configurations().size() > 1)
            settings.remove(settings.selectedId());
        settings.remove(settings.selectedId());
        QCOMPARE(settings.configurations().size(), 1);
    }

    void resetKeepsIdentityKeyAndPreferences()
    {
        Settings settings(m_secrets, m_catalog);
        const QString id = settings.addProvider(ProviderKind::Anthropic);
        Configuration cfg = settings.selected();
        cfg.name = "Custom";
        cfg.endpoint = "http://example.com/x";
        cfg.model = "custom-model";
        cfg.maxToolCallRounds = 3;
        cfg.allowInsecureHTTP = true;
        settings.update(cfg);
        QVERIFY(!settings.selected().allowInsecureHTTP); // a new address asks again
        settings.setAPIKey("key");
        settings.setContextOverride(65'536);

        settings.resetSelected();
        cfg = settings.selected();
        QCOMPARE(cfg.id, id);
        QCOMPARE(cfg.name, "Custom");
        QVERIFY(cfg.endpoint.isEmpty() && cfg.model.isEmpty());
        QCOMPARE(cfg.maxToolCallRounds, Configuration::kDefaultMaxToolCallRounds);
        QCOMPARE(settings.apiKey(id), "key");
        settings.selectModel("custom-model");
        QCOMPARE(settings.contextOverride(), 65'536);
    }

    void aMissingModelIsTakenFromTheList()
    {
        Settings settings(m_secrets, m_catalog);
        settings.addProvider(ProviderKind::OpenAICompatible);
        Configuration cfg = settings.selected();
        cfg.endpoint = "https://example.test/v1";
        settings.update(cfg);
        settings.setAPIKey("k");
        settings.loadCatalog();
        QCOMPARE(settings.catalogState(), Settings::CatalogState::Loaded);
        QCOMPARE(settings.selected().model, "alpha-model");
        settings.selectModel("zeta-model");
        settings.setAPIKey("k2");
        QCOMPARE(settings.catalogState(), Settings::CatalogState::Idle);
        settings.loadCatalog();
        QCOMPARE(settings.selected().model, "zeta-model");
        QCOMPARE(m_requests.size(), 2); // a new key asks again
    }

    void connectionTestsReportPerProfile()
    {
        ScriptedClient client;
        Settings settings(m_secrets, m_catalog, &client);
        const QString id = settings.addProvider(ProviderKind::OpenAI);
        settings.testConnection();
        QCOMPARE(settings.status(id).state, ConnectionStatus::Failed); // no key yet
        settings.setAPIKey("k");
        QCOMPARE(settings.status(id).state, ConnectionStatus::Untested);

        Configuration cfg = settings.selected();
        cfg.endpoint = "http://127.0.0.1:9/v1";
        settings.update(cfg);
        settings.testConnection();
        QCOMPARE(settings.status(id).state, ConnectionStatus::Testing);
        emit client.finished({});
        QCOMPARE(settings.status(id).state, ConnectionStatus::Succeeded);
        QCOMPARE(settings.status(id).detail, cfg.resolvedModel());

        settings.testConnection();
        settings.addProvider(ProviderKind::Ollama);
        QCOMPARE(settings.status(id).state, ConnectionStatus::Untested);
        emit client.failed("late");
        QCOMPARE(settings.status(settings.selectedId()).state, ConnectionStatus::Untested);
    }

    void refreshReachesEveryProfile()
    {
        const QDateTime then = QDateTime::currentDateTimeUtc().addDays(-10);
        writeSnapshot(bundled(), then, {openRouterModel("qwen3:8b", 32'768)});
        Settings settings(m_secrets, m_catalog);
        settings.addProvider(ProviderKind::Ollama);
        settings.selectModel("qwen3:8b");
        const Configuration ollama = settings.selected();
        settings.addProvider(ProviderKind::OpenRouter);
        settings.selectModel("qwen3:8b");
        const Configuration router = settings.selected();
        m_response = {0, {}, "offline"};
        int calls = 0;
        const auto done = [&calls] { ++calls; };
        settings.ensureModelMetadata(ollama, done, then.addSecs(1));
        settings.ensureModelMetadata(router, done, then.addSecs(1));
        QCOMPARE(calls, 2);
        QCOMPARE(settings.context(ollama).tokens, 32'768);
        QCOMPARE(settings.context(router).source, ContextResolution::Catalog);

        m_response = {200, R"({"data":[{"id":"qwen3:8b","name":"Vendor: Qwen","context_length":131072,
                                        "architecture":{"input_modalities":["text"]}}]})", {}};
        settings.loadCatalog(true);
        QCOMPARE(settings.metadataState(), Settings::MetadataState::Succeeded);
        QCOMPARE(settings.context(ollama).tokens, 131'072);
        QCOMPARE(settings.context(router).tokens, 131'072);
        QCOMPARE(settings.supportsImageInput(ollama), std::optional<bool>(false));
        QCOMPARE(settings.modelDisplayName(router), "Qwen");
    }

    void requestTimeLoadingReusesFreshData()
    {
        Settings settings(m_secrets, m_catalog);
        settings.addProvider(ProviderKind::OpenRouter);
        const QDateTime now = QDateTime::currentDateTimeUtc().addSecs(5);
        settings.ensureModelMetadata(settings.selected(), [] {}, now);
        settings.ensureModelMetadata(settings.selected(), [] {}, now.addSecs(1));
        QCOMPARE(m_requests.size(), 0);
        settings.ensureModelMetadata(settings.selected(), [] {}, now.addDays(1));
        QCOMPARE(m_requests.size(), 1);
    }

    void disablingWithdrawsConsent()
    {
        {
            Settings settings(m_secrets, m_catalog);
            QVERIFY(settings.isEnabled() && !settings.hasConsent());
            settings.setConsent(true);
            QVERIFY(Settings(m_secrets, m_catalog).hasConsent());
            settings.setEnabled(false);
        }
        Settings settings(m_secrets, m_catalog);
        QVERIFY(!settings.isEnabled());
        settings.setEnabled(true);
        QVERIFY(!settings.hasConsent());
    }
};

QTEST_GUILESS_MAIN(AISettingsTest)
#include "AISettingsTest.moc"
