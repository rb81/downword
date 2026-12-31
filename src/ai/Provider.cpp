#include "Provider.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

namespace ai {

QList<ProviderInfo> providers()
{
    return {
        {ProviderKind::OpenAI, QStringLiteral("openai"), QStringLiteral("OpenAI"),
         QStringLiteral("https://api.openai.com/v1/responses"),
         QStringLiteral("gpt-5-mini"), true},
        {ProviderKind::OpenAICompatible, QStringLiteral("openai-compatible"),
         QStringLiteral("OpenAI Compatible"),
         QStringLiteral("https://api.example.com/v1/chat/completions"),
         QString(), true},
        {ProviderKind::OpenRouter, QStringLiteral("openrouter"), QStringLiteral("OpenRouter"),
         QStringLiteral("https://openrouter.ai/api/v1/chat/completions"),
         QStringLiteral("openai/gpt-5-mini"), true},
        {ProviderKind::Ollama, QStringLiteral("ollama"), QStringLiteral("Ollama"),
         QStringLiteral("http://localhost:11434/v1/chat/completions"),
         QStringLiteral("qwen3:8b"), false},
        {ProviderKind::Gemini, QStringLiteral("gemini"), QStringLiteral("Google Gemini"),
         QStringLiteral("https://generativelanguage.googleapis.com/v1beta/interactions"),
         QStringLiteral("gemini-3.8-flash"), true},
        {ProviderKind::Anthropic, QStringLiteral("anthropic"), QStringLiteral("Anthropic"),
         QStringLiteral("https://api.anthropic.com/v1/messages"),
         QStringLiteral("claude-opus-4-7"), true},
    };
}

const ProviderInfo &providerInfo(ProviderKind kind)
{
    static const QList<ProviderInfo> all = providers();
    for (const ProviderInfo &info : all) {
        if (info.kind == kind)
            return info;
    }
    return all.first();
}

ProviderKind providerKindFromId(const QString &id, bool *ok)
{
    for (const ProviderInfo &info : providers()) {
        if (info.id == id) {
            if (ok)
                *ok = true;
            return info.kind;
        }
    }
    if (ok)
        *ok = false;
    return ProviderKind::OpenAI;
}

QString Configuration::displayName() const
{
    const QString trimmed = name.trimmed();
    return trimmed.isEmpty() ? providerInfo(provider).displayName : trimmed;
}

QString Configuration::resolvedEndpoint() const
{
    const QString trimmed = endpoint.trimmed();
    return trimmed.isEmpty() ? providerInfo(provider).defaultEndpoint : trimmed;
}

QString Configuration::resolvedModel() const
{
    const QString trimmed = model.trimmed();
    return trimmed.isEmpty() ? providerInfo(provider).defaultModel : trimmed;
}

Configuration Configuration::preset(ProviderKind provider, const QString &name)
{
    Configuration cfg;
    cfg.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    cfg.provider = provider;
    cfg.name = name.isEmpty() ? providerInfo(provider).displayName : name;
    return cfg;
}

bool Configuration::isLocalEndpoint() const
{
    const QString host = QUrl(resolvedEndpoint()).host().toLower();
    return host == QLatin1String("localhost") || host.endsWith(QLatin1String(".localhost"))
        || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1");
}

bool Configuration::requiresInsecureHTTPAcknowledgement() const
{
    return (provider == ProviderKind::Ollama || provider == ProviderKind::OpenAICompatible)
        && QUrl(resolvedEndpoint()).scheme().toLower() == QLatin1String("http")
        && !isLocalEndpoint();
}

Configuration Configuration::normalized() const
{
    Configuration copy = *this;
    const ProviderInfo &info = providerInfo(provider);
    if (copy.endpoint.trimmed() == info.defaultEndpoint)
        copy.endpoint.clear();
    if (copy.model.trimmed() == info.defaultModel)
        copy.model.clear();
    if (provider != ProviderKind::Anthropic)
        copy.anthropicWorkspaceID.clear();
    return copy;
}

QUrl Configuration::validatedEndpoint(QString *error) const
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return QUrl();
    };
    QUrl url(resolvedEndpoint(), QUrl::StrictMode);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty()
        || (scheme != QLatin1String("https") && scheme != QLatin1String("http")))
        return fail(QStringLiteral("Enter a valid endpoint URL."));

    if (provider == ProviderKind::OpenAICompatible) {
        QString path = url.path();
        while (path.endsWith(QLatin1Char('/')))
            path.chop(1);
        if (path.isEmpty())
            url.setPath(QStringLiteral("/v1/chat/completions"));
        else if (path.endsWith(QLatin1String("/v1")))
            url.setPath(path + QStringLiteral("/chat/completions"));
    }

    if (scheme == QLatin1String("http") && !isLocalEndpoint()
        && !(requiresInsecureHTTPAcknowledgement() && allowInsecureHTTP))
        return fail(QStringLiteral("This endpoint uses plain HTTP. Use HTTPS, or allow "
                                   "unencrypted HTTP in the connection settings."));
    return url;
}

QUrl Configuration::modelListURL(QString *error) const
{
    QUrl url = validatedEndpoint(error);
    if (url.isEmpty())
        return url;
    const auto parent = [](const QString &path) {
        return path.left(path.lastIndexOf(QLatin1Char('/')));
    };
    switch (provider) {
    case ProviderKind::OpenAI:
        url.setPath(parent(url.path()) + QStringLiteral("/models"));
        break;
    case ProviderKind::OpenAICompatible:
    case ProviderKind::OpenRouter:
        url.setPath(parent(parent(url.path())) + QStringLiteral("/models"));
        break;
    case ProviderKind::Ollama:
        url.setPath(QStringLiteral("/api/tags"));
        url.setQuery(QString());
        break;
    case ProviderKind::Gemini: {
        QString version = QStringLiteral("v1beta");
        for (const QString &part : url.path().split(QLatin1Char('/'))) {
            if (part.startsWith(QLatin1String("v1"))) {
                version = part;
                break;
            }
        }
        url.setPath(QStringLiteral("/%1/models").arg(version));
        url.setQuery(QStringLiteral("pageSize=1000"));
        break;
    }
    case ProviderKind::Anthropic:
        url.setPath(parent(url.path()) + QStringLiteral("/models"));
        url.setQuery(QStringLiteral("limit=1000"));
        break;
    }
    return url;
}

Configuration::Problem Configuration::validate(const QString &apiKey, QString *error) const
{
    const auto fail = [error](Problem problem, const QString &message) {
        if (error)
            *error = message;
        return problem;
    };
    QString endpointError;
    if (validatedEndpoint(&endpointError).isEmpty())
        return fail(Problem::Endpoint, endpointError);
    const QString workspace = anthropicWorkspaceID.trimmed();
    if (provider == ProviderKind::Anthropic && !workspace.isEmpty()
        && !workspace.startsWith(QLatin1String("wrkspc_")))
        return fail(Problem::WorkspaceID,
                    QStringLiteral("Enter an Anthropic workspace ID beginning with wrkspc_."));
    if (providerInfo(provider).requiresAPIKey && apiKey.trimmed().isEmpty())
        return fail(Problem::MissingKey, QStringLiteral("Enter an API key for this provider."));
    if (resolvedModel().isEmpty())
        return fail(Problem::MissingModel, QStringLiteral("Enter a model name."));
    return Problem::None;
}

namespace {

constexpr qint64 kMaxStreamBytes = 16 * 1024 * 1024;

void addHeader(QList<QPair<QByteArray, QByteArray>> &headers, const QByteArray &name,
               const QByteArray &value)
{
    headers.append(qMakePair(name, value));
}

QByteArray json(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonArray writeToolCalls(const QList<ToolCall> &calls)
{
    QJsonArray array;
    for (const ToolCall &call : calls)
        array.append(QJsonObject{
            {QStringLiteral("id"), call.id},
            {QStringLiteral("type"), QStringLiteral("function")},
            {QStringLiteral("function"),
             QJsonObject{{QStringLiteral("name"), call.name},
                         {QStringLiteral("arguments"), call.arguments}}},
        });
    return array;
}

QList<ToolCall> readToolCalls(const QJsonArray &array)
{
    QList<ToolCall> calls;
    for (const QJsonValue &value : array) {
        const QJsonValue function = value[QStringLiteral("function")];
        calls.append({value[QStringLiteral("id")].toString(),
                      function[QStringLiteral("name")].toString(),
                      function[QStringLiteral("arguments")].toString()});
    }
    return calls;
}

QJsonObject argumentsObject(const QString &text)
{
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

QString argumentsText(const QJsonValue &value)
{
    if (value.isString())
        return value.toString();
    return value.isObject() ? QString::fromUtf8(json(value.toObject())) : QStringLiteral("{}");
}

QString imageMediaType(const ContentPart &part)
{
    return part.mediaType.isEmpty() ? QStringLiteral("image/png") : part.mediaType;
}

QString imageBase64(const ContentPart &part)
{
    return QString::fromLatin1(part.imageData.toBase64());
}

QString dataURL(const ContentPart &part)
{
    return QStringLiteral("data:%1;base64,%2").arg(imageMediaType(part), imageBase64(part));
}

QJsonObject typedText(const QString &type, const QString &text)
{
    return {{QStringLiteral("type"), type}, {QStringLiteral("text"), text}};
}

QJsonObject plainText(const QString &text)
{
    return typedText(QStringLiteral("text"), text);
}

QString systemText(const QList<ChatMessage> &messages)
{
    QStringList parts;
    for (const ChatMessage &message : messages) {
        if (message.role == QLatin1String("system") && !message.content.isEmpty())
            parts.append(message.content);
    }
    return parts.join(QStringLiteral("\n\n"));
}

// Chat Completions (OpenRouter, OpenAI Compatible, Ollama).
QJsonObject chatCompletionsBody(const QList<ChatMessage> &messages,
                                const QList<ToolDefinition> &tools, bool stream)
{
    QJsonArray messageArray;
    for (const ChatMessage &message : messages) {
        QJsonObject wire{{QStringLiteral("role"), message.role}};
        if (!message.parts.isEmpty()) {
            QJsonArray parts;
            for (const ContentPart &part : message.parts) {
                if (part.kind == ContentPart::Text)
                    parts.append(plainText(part.text));
                else
                    parts.append(QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("image_url")},
                        {QStringLiteral("image_url"),
                         QJsonObject{{QStringLiteral("url"), dataURL(part)},
                                     {QStringLiteral("detail"), QStringLiteral("auto")}}},
                    });
            }
            wire.insert(QStringLiteral("content"), parts);
        } else if (!message.content.isEmpty() || message.toolCalls.isEmpty()) {
            wire.insert(QStringLiteral("content"), message.content);
        }
        if (!message.toolCalls.isEmpty())
            wire.insert(QStringLiteral("tool_calls"), writeToolCalls(message.toolCalls));
        if (!message.toolCallId.isEmpty())
            wire.insert(QStringLiteral("tool_call_id"), message.toolCallId);
        messageArray.append(wire);
    }
    QJsonObject body{{QStringLiteral("messages"), messageArray},
                     {QStringLiteral("stream"), stream}};
    if (!tools.isEmpty()) {
        QJsonArray array;
        for (const ToolDefinition &tool : tools)
            array.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function")},
                {QStringLiteral("function"),
                 QJsonObject{{QStringLiteral("name"), tool.name},
                             {QStringLiteral("description"), tool.description},
                             {QStringLiteral("parameters"), tool.parameters}}},
            });
        body.insert(QStringLiteral("tools"), array);
    }
    return body;
}

QJsonArray flatTools(const QList<ToolDefinition> &tools)
{
    QJsonArray array;
    for (const ToolDefinition &tool : tools)
        array.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("function")},
                                 {QStringLiteral("name"), tool.name},
                                 {QStringLiteral("description"), tool.description},
                                 {QStringLiteral("parameters"), tool.parameters}});
    return array;
}

QJsonObject responsesBody(const QList<ChatMessage> &messages, int maxCompletionTokens,
                          const QList<ToolDefinition> &tools, bool stream)
{
    QJsonArray input;
    for (const ChatMessage &message : messages) {
        if (message.role == QLatin1String("tool")) {
            input.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function_call_output")},
                {QStringLiteral("call_id"), message.toolCallId},
                {QStringLiteral("output"), message.content},
            });
        } else if (message.role == QLatin1String("assistant")) {
            if (!message.providerItems.isEmpty()) {
                for (const QJsonValue &item : message.providerItems)
                    input.append(item);
                continue;
            }
            if (!message.content.isEmpty())
                input.append(QJsonObject{{QStringLiteral("role"), message.role},
                                         {QStringLiteral("content"), message.content}});
            for (const ToolCall &call : message.toolCalls)
                input.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("function_call")},
                    {QStringLiteral("call_id"), call.id},
                    {QStringLiteral("name"), call.name},
                    {QStringLiteral("arguments"), call.arguments},
                });
        } else {
            QJsonValue content = message.content;
            if (!message.parts.isEmpty()) {
                QJsonArray parts;
                for (const ContentPart &part : message.parts) {
                    if (part.kind == ContentPart::Text)
                        parts.append(typedText(QStringLiteral("input_text"), part.text));
                    else
                        parts.append(QJsonObject{
                            {QStringLiteral("type"), QStringLiteral("input_image")},
                            {QStringLiteral("image_url"), dataURL(part)}});
                }
                content = parts;
            }
            input.append(QJsonObject{{QStringLiteral("role"), message.role},
                                     {QStringLiteral("content"), content}});
        }
    }
    QJsonObject body{{QStringLiteral("input"), input},
                     {QStringLiteral("stream"), stream},
                     {QStringLiteral("max_output_tokens"), maxCompletionTokens}};
    if (!tools.isEmpty())
        body.insert(QStringLiteral("tools"), flatTools(tools));
    return body;
}

QJsonObject anthropicBody(const QList<ChatMessage> &messages, int maxCompletionTokens,
                          const QList<ToolDefinition> &tools, bool stream)
{
    QJsonArray messageArray;
    const auto append = [&messageArray](const QString &role, const QJsonArray &blocks) {
        messageArray.append(QJsonObject{{QStringLiteral("role"), role},
                                        {QStringLiteral("content"), blocks}});
    };
    for (int i = 0; i < messages.size(); ++i) {
        const ChatMessage &message = messages.at(i);
        QJsonArray blocks;
        if (message.role == QLatin1String("system"))
            continue;
        if (message.role == QLatin1String("tool")) {
            // All results of one round belong in a single user message.
            for (; i < messages.size() && messages.at(i).role == QLatin1String("tool"); ++i)
                blocks.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("tool_result")},
                    {QStringLiteral("tool_use_id"), messages.at(i).toolCallId},
                    {QStringLiteral("content"), messages.at(i).content},
                });
            --i;
            append(QStringLiteral("user"), blocks);
        } else if (message.role == QLatin1String("assistant")) {
            if (!message.content.isEmpty())
                blocks.append(plainText(message.content));
            for (const ToolCall &call : message.toolCalls)
                blocks.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("tool_use")},
                    {QStringLiteral("id"), call.id},
                    {QStringLiteral("name"), call.name},
                    {QStringLiteral("input"), argumentsObject(call.arguments)},
                });
            append(QStringLiteral("assistant"), blocks);
        } else {
            for (const ContentPart &part : message.parts) {
                if (part.kind == ContentPart::Text)
                    blocks.append(plainText(part.text));
                else
                    blocks.append(QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("image")},
                        {QStringLiteral("source"),
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("base64")},
                                     {QStringLiteral("media_type"), imageMediaType(part)},
                                     {QStringLiteral("data"), imageBase64(part)}}},
                    });
            }
            if (message.parts.isEmpty() && !message.content.isEmpty())
                blocks.append(plainText(message.content));
            append(QStringLiteral("user"), blocks);
        }
    }

    QJsonObject body{{QStringLiteral("max_tokens"), qMax(1, maxCompletionTokens)},
                     {QStringLiteral("messages"), messageArray},
                     {QStringLiteral("stream"), stream}};
    const QString system = systemText(messages);
    if (!system.isEmpty())
        body.insert(QStringLiteral("system"), system);
    if (!tools.isEmpty()) {
        QJsonArray array;
        for (const ToolDefinition &tool : tools)
            array.append(QJsonObject{{QStringLiteral("name"), tool.name},
                                     {QStringLiteral("description"), tool.description},
                                     {QStringLiteral("input_schema"), tool.parameters}});
        body.insert(QStringLiteral("tools"), array);
    }
    return body;
}

QJsonObject geminiBody(const QList<ChatMessage> &messages, int maxCompletionTokens,
                       const QList<ToolDefinition> &tools, bool stream)
{
    QJsonArray input;
    QHash<QString, QString> toolNames;
    for (const ChatMessage &message : messages) {
        if (message.role == QLatin1String("system"))
            continue;
        if (message.role == QLatin1String("tool")) {
            input.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function_result")},
                {QStringLiteral("call_id"), message.toolCallId},
                {QStringLiteral("name"), toolNames.value(message.toolCallId)},
                {QStringLiteral("result"), QJsonArray{plainText(message.content)}},
            });
        } else if (message.role == QLatin1String("assistant")) {
            for (const ToolCall &call : message.toolCalls)
                toolNames.insert(call.id, call.name);
            if (!message.providerItems.isEmpty()) {
                for (const QJsonValue &item : message.providerItems)
                    input.append(item);
                continue;
            }
            if (!message.content.isEmpty())
                input.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("model_output")},
                    {QStringLiteral("content"), QJsonArray{plainText(message.content)}},
                });
            for (const ToolCall &call : message.toolCalls)
                input.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("function_call")},
                    {QStringLiteral("id"), call.id},
                    {QStringLiteral("name"), call.name},
                    {QStringLiteral("arguments"), argumentsObject(call.arguments)},
                });
        } else {
            QJsonArray content;
            for (const ContentPart &part : message.parts) {
                if (part.kind == ContentPart::Text)
                    content.append(plainText(part.text));
                else
                    content.append(QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("image")},
                        {QStringLiteral("mime_type"), imageMediaType(part)},
                        {QStringLiteral("data"), imageBase64(part)}});
            }
            if (message.parts.isEmpty())
                content.append(plainText(message.content));
            input.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("user_input")},
                                     {QStringLiteral("content"), content}});
        }
    }
    QJsonObject body{
        {QStringLiteral("input"), input},
        {QStringLiteral("stream"), stream},
        {QStringLiteral("store"), false},
        {QStringLiteral("generation_config"),
         QJsonObject{{QStringLiteral("max_output_tokens"), maxCompletionTokens}}},
    };
    const QString system = systemText(messages);
    if (!system.isEmpty())
        body.insert(QStringLiteral("system_instruction"), system);
    if (!tools.isEmpty())
        body.insert(QStringLiteral("tools"), flatTools(tools));
    return body;
}

Usage readUsage(ProviderKind kind, const QJsonValue &value)
{
    const bool gemini = kind == ProviderKind::Gemini;
    const bool named = kind == ProviderKind::OpenAI || kind == ProviderKind::Anthropic;
    const auto read = [&value](const char *key) { return value[QLatin1String(key)].toInt(-1); };
    Usage usage;
    usage.promptTokens = read(gemini ? "total_input_tokens" : named ? "input_tokens" : "prompt_tokens");
    usage.completionTokens =
        read(gemini ? "total_output_tokens" : named ? "output_tokens" : "completion_tokens");
    usage.totalTokens = read("total_tokens");
    if (usage.totalTokens < 0 && usage.promptTokens >= 0 && usage.completionTokens >= 0)
        usage.totalTokens = usage.promptTokens + usage.completionTokens;
    return usage;
}

void readResponsesItems(const QJsonArray &output, QString &text, QList<ToolCall> &calls)
{
    for (const QJsonValue &item : output) {
        const QString type = item[QStringLiteral("type")].toString();
        if (type == QLatin1String("message")) {
            for (const QJsonValue &block : item[QStringLiteral("content")].toArray()) {
                if (block[QStringLiteral("type")].toString() == QLatin1String("output_text"))
                    text += block[QStringLiteral("text")].toString();
            }
        } else if (type == QLatin1String("function_call")) {
            calls.append({item[QStringLiteral("call_id")].toString(),
                          item[QStringLiteral("name")].toString(),
                          argumentsText(item[QStringLiteral("arguments")])});
        }
    }
}

QJsonArray modelSteps(const QJsonArray &steps)
{
    QJsonArray result;
    for (const QJsonValue &step : steps) {
        if (step[QStringLiteral("type")].toString() != QLatin1String("user_input"))
            result.append(step);
    }
    return result;
}

void readGeminiSteps(const QJsonArray &steps, QString &text, QList<ToolCall> &calls)
{
    int index = 0;
    for (const QJsonValue &step : steps) {
        const QString type = step[QStringLiteral("type")].toString();
        if (type == QLatin1String("model_output")) {
            for (const QJsonValue &block : step[QStringLiteral("content")].toArray()) {
                if (block[QStringLiteral("type")].toString() == QLatin1String("text"))
                    text += block[QStringLiteral("text")].toString();
            }
        } else if (type == QLatin1String("function_call")) {
            calls.append({step[QStringLiteral("id")].toString(QStringLiteral("call_%1").arg(index)),
                          step[QStringLiteral("name")].toString(),
                          argumentsText(step[QStringLiteral("arguments")])});
        }
        ++index;
    }
}

QStringList functionCallIds(const QJsonArray &steps)
{
    QStringList ids;
    for (const QJsonValue &step : steps) {
        if (step[QStringLiteral("type")].toString() == QLatin1String("function_call"))
            ids.append(step[QStringLiteral("id")].toString());
    }
    return ids;
}

QString excerpt(const QString &text)
{
    const QString collapsed = text.simplified();
    return collapsed.size() > 300 ? collapsed.left(300) + QChar(0x2026) : collapsed;
}

QString errorText(const QJsonValue &error)
{
    if (error.isString())
        return error.toString();
    const QString message = error[QStringLiteral("message")].toString();
    return message.isEmpty() ? error[QStringLiteral("status")].toString() : message;
}

QString providerStopped(const QString &detail)
{
    return QStringLiteral("The AI provider stopped the response: %1").arg(detail);
}

} // namespace

QJsonObject messageToJson(const ChatMessage &message)
{
    QJsonObject object{{QStringLiteral("role"), message.role}};
    if (!message.content.isEmpty())
        object.insert(QStringLiteral("content"), message.content);
    if (!message.parts.isEmpty()) {
        QJsonArray parts;
        for (const ContentPart &part : message.parts) {
            if (part.kind == ContentPart::Text)
                parts.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                         {QStringLiteral("text"), part.text}});
            else
                parts.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("image")},
                                         {QStringLiteral("attachmentID"), part.attachmentId},
                                         {QStringLiteral("mediaType"), part.mediaType},
                                         {QStringLiteral("width"), part.width},
                                         {QStringLiteral("height"), part.height}});
        }
        object.insert(QStringLiteral("contentParts"), parts);
    }
    if (!message.toolCalls.isEmpty())
        object.insert(QStringLiteral("tool_calls"), writeToolCalls(message.toolCalls));
    if (!message.toolCallId.isEmpty())
        object.insert(QStringLiteral("tool_call_id"), message.toolCallId);
    if (!message.providerItems.isEmpty())
        object.insert(QStringLiteral("providerItems"), message.providerItems);
    return object;
}

ChatMessage messageFromJson(const QJsonObject &object)
{
    ChatMessage message;
    message.role = object[QStringLiteral("role")].toString();
    message.content = object[QStringLiteral("content")].toString();
    for (const QJsonValue &value : object[QStringLiteral("contentParts")].toArray()) {
        ContentPart part;
        part.kind = value[QStringLiteral("kind")].toString() == QLatin1String("image")
            ? ContentPart::Image
            : ContentPart::Text;
        part.text = value[QStringLiteral("text")].toString();
        part.attachmentId = value[QStringLiteral("attachmentID")].toString();
        part.mediaType = value[QStringLiteral("mediaType")].toString();
        part.width = value[QStringLiteral("width")].toInt();
        part.height = value[QStringLiteral("height")].toInt();
        message.parts.append(part);
    }
    message.toolCalls = readToolCalls(object[QStringLiteral("tool_calls")].toArray());
    message.toolCallId = object[QStringLiteral("tool_call_id")].toString();
    message.providerItems = object[QStringLiteral("providerItems")].toArray();
    return message;
}

QList<QPair<QByteArray, QByteArray>> requestHeaders(const Configuration &cfg, const QString &apiKey)
{
    QList<QPair<QByteArray, QByteArray>> headers;
    const QByteArray key = apiKey.trimmed().toUtf8();
    switch (cfg.provider) {
    case ProviderKind::Anthropic:
        if (!key.isEmpty())
            addHeader(headers, "x-api-key", key);
        if (!cfg.anthropicWorkspaceID.trimmed().isEmpty())
            addHeader(headers, "anthropic-workspace-id",
                      cfg.anthropicWorkspaceID.trimmed().toUtf8());
        addHeader(headers, "anthropic-version", "2023-06-01");
        return headers;
    case ProviderKind::Gemini:
        if (!key.isEmpty())
            addHeader(headers, "x-goog-api-key", key);
        return headers;
    case ProviderKind::OpenRouter:
        addHeader(headers, "X-Title", "Downword");
        addHeader(headers, "HTTP-Referer", "https://downword.app");
        break;
    default:
        break;
    }
    if (!key.isEmpty())
        addHeader(headers, "Authorization", "Bearer " + key);
    return headers;
}

Request buildRequest(const Configuration &cfg, const QString &apiKey,
                     const QList<ChatMessage> &messages, int maxCompletionTokens,
                     const QList<ToolDefinition> &tools, bool stream)
{
    Request request;
    request.url = cfg.validatedEndpoint();
    request.headers = requestHeaders(cfg, apiKey);
    addHeader(request.headers, "Content-Type", "application/json");
    addHeader(request.headers, "Accept", stream ? "text/event-stream" : "application/json");

    QJsonObject body;
    QString model = cfg.resolvedModel();
    switch (cfg.provider) {
    case ProviderKind::OpenAI:
        body = responsesBody(messages, maxCompletionTokens, tools, stream);
        break;
    case ProviderKind::Anthropic:
        body = anthropicBody(messages, maxCompletionTokens, tools, stream);
        break;
    case ProviderKind::Gemini:
        body = geminiBody(messages, maxCompletionTokens, tools, stream);
        if (model.startsWith(QLatin1String("models/")))
            model.remove(0, 7);
        break;
    default:
        body = chatCompletionsBody(messages, tools, stream);
        break;
    }
    body.insert(QStringLiteral("model"), model);
    request.body = json(body);
    return request;
}

ErrorDetails parseErrorBody(const QByteArray &body)
{
    ErrorDetails details;
    const QJsonDocument document = QJsonDocument::fromJson(body);
    const QJsonValue error = document.isArray()
        ? document.array().at(0)[QStringLiteral("error")]
        : document.object().value(QStringLiteral("error"));
    if (!error.isString() && !error.isObject()) {
        details.message = excerpt(QString::fromUtf8(body.left(4096)));
        return details;
    }
    details.message = excerpt(errorText(error));
    for (const QJsonValue &detail : error[QStringLiteral("details")].toArray()) {
        QString delay = detail[QStringLiteral("retryDelay")].toString(); // "30s", "1.5s"
        if (!delay.endsWith(QLatin1Char('s')))
            continue;
        delay.chop(1);
        bool ok = false;
        const double seconds = delay.toDouble(&ok);
        if (ok) {
            details.retryAfter = seconds;
            break;
        }
    }
    return details;
}

Completion parseResponse(ProviderKind kind, int httpStatus, const QByteArray &body)
{
    Completion completion;
    if (httpStatus >= 400) {
        const QString message = parseErrorBody(body).message;
        completion.error = message.isEmpty()
            ? QStringLiteral("The AI request failed with HTTP %1.").arg(httpStatus)
            : QStringLiteral("The AI request failed (HTTP %1): %2").arg(httpStatus).arg(message);
        return completion;
    }
    const QJsonDocument document = QJsonDocument::fromJson(body);
    if (!document.isObject()) {
        completion.error = QStringLiteral("Could not read the provider's response.");
        return completion;
    }

    const QJsonObject root = document.object();
    const QString error = errorText(root.value(QStringLiteral("error")));
    if (!error.isEmpty()) {
        completion.error = providerStopped(error);
        return completion;
    }

    completion.usage = readUsage(kind, root.value(QStringLiteral("usage")));
    switch (kind) {
    case ProviderKind::OpenAI:
        completion.providerItems = root.value(QStringLiteral("output")).toArray();
        completion.finishReason = root.value(QStringLiteral("status")).toString();
        readResponsesItems(completion.providerItems, completion.text, completion.toolCalls);
        break;
    case ProviderKind::Anthropic:
        completion.finishReason = root.value(QStringLiteral("stop_reason")).toString();
        for (const QJsonValue &block : root.value(QStringLiteral("content")).toArray()) {
            const QString type = block[QStringLiteral("type")].toString();
            if (type == QLatin1String("text"))
                completion.text += block[QStringLiteral("text")].toString();
            else if (type == QLatin1String("tool_use"))
                completion.toolCalls.append({block[QStringLiteral("id")].toString(),
                                             block[QStringLiteral("name")].toString(),
                                             argumentsText(block[QStringLiteral("input")])});
        }
        break;
    case ProviderKind::Gemini:
        completion.providerItems = modelSteps(root.value(QStringLiteral("steps")).toArray());
        completion.finishReason = root.value(QStringLiteral("status")).toString();
        readGeminiSteps(completion.providerItems, completion.text, completion.toolCalls);
        break;
    default: {
        const QJsonArray choices = root.value(QStringLiteral("choices")).toArray();
        const QJsonValue choice = choices.isEmpty() ? QJsonValue() : choices.first();
        const QJsonValue message = choice[QStringLiteral("message")];
        completion.text = message[QStringLiteral("content")].toString();
        completion.toolCalls = readToolCalls(message[QStringLiteral("tool_calls")].toArray());
        completion.finishReason = choice[QStringLiteral("finish_reason")].toString();
        break;
    }
    }
    if (completion.text.isEmpty() && completion.toolCalls.isEmpty())
        completion.error = QStringLiteral("The provider returned an empty reply.");
    return completion;
}

// ---------------------------------------------------------------- streaming

QList<QByteArray> SSEDecoder::feed(const QByteArray &data)
{
    m_buffer += data;
    QList<QByteArray> events;
    qsizetype start = 0;
    for (qsizetype newline = m_buffer.indexOf('\n'); newline >= 0;
         newline = m_buffer.indexOf('\n', start)) {
        processLine(m_buffer.mid(start, newline - start), events);
        start = newline + 1;
    }
    m_buffer.remove(0, start);
    if (m_buffer.size() > kMaxEventBytes)
        m_error = QStringLiteral("The AI stream contained an oversized event.");
    return events;
}

QList<QByteArray> SSEDecoder::finish()
{
    QList<QByteArray> events;
    if (!m_buffer.isEmpty())
        processLine(m_buffer, events);
    m_buffer.clear();
    emitEvent(events);
    return events;
}

void SSEDecoder::processLine(QByteArray line, QList<QByteArray> &events)
{
    if (line.endsWith('\r'))
        line.chop(1);
    if (line.isEmpty()) {
        emitEvent(events);
    } else if (line.startsWith("data:")) {
        line.remove(0, line.startsWith("data: ") ? 6 : 5);
        if (m_hasData)
            m_event += '\n';
        m_event += line;
        m_hasData = true;
        if (m_event.size() > kMaxEventBytes)
            m_error = QStringLiteral("The AI stream contained an oversized event.");
    }
}

void SSEDecoder::emitEvent(QList<QByteArray> &events)
{
    if (m_hasData)
        events.append(m_event);
    m_event.clear();
    m_hasData = false;
}

QString StreamReader::feed(const QByteArray &data)
{
    m_bytes += data.size();
    if (m_bytes > kMaxStreamBytes) {
        m_error = QStringLiteral("The AI response exceeded the allowed size.");
        return {};
    }
    const QString text = consume(m_sse.feed(data));
    if (m_error.isEmpty())
        m_error = m_sse.error();
    return text;
}

QString StreamReader::finish()
{
    return consume(m_sse.finish());
}

QString StreamReader::consume(const QList<QByteArray> &events)
{
    QString text;
    for (const QByteArray &payload : events) {
        if (m_done || failed())
            break;
        if (payload.trimmed() == "[DONE]") {
            m_done = true;
            break;
        }
        const QJsonDocument document = QJsonDocument::fromJson(payload);
        if (!document.isObject()) {
            m_error = QStringLiteral("The AI response could not be read.");
            break;
        }
        const QJsonObject event = document.object();
        const QString error = errorText(event.value(QStringLiteral("error")));
        if (!error.isEmpty()) {
            m_error = providerStopped(error);
            break;
        }
        switch (m_kind) {
        case ProviderKind::OpenAI: text += consumeResponses(event); break;
        case ProviderKind::Anthropic: text += consumeAnthropic(event); break;
        case ProviderKind::Gemini: text += consumeGemini(event); break;
        default: text += consumeChat(event); break;
        }
    }
    m_text += text;
    return text;
}

void StreamReader::addCall(int index, const QString &id, const QString &name,
                           const QString &arguments)
{
    PartialCall &call = m_calls[index];
    call.id += id;
    call.name += name;
    call.arguments += arguments;
}

void StreamReader::mergeUsage(const Usage &usage)
{
    if (usage.promptTokens >= 0)
        m_usage.promptTokens = usage.promptTokens;
    if (usage.completionTokens >= 0)
        m_usage.completionTokens = usage.completionTokens;
    if (usage.totalTokens >= 0)
        m_usage.totalTokens = usage.totalTokens;
    else if (m_usage.promptTokens >= 0 && m_usage.completionTokens >= 0)
        m_usage.totalTokens = m_usage.promptTokens + m_usage.completionTokens;
}

QString StreamReader::consumeChat(const QJsonObject &event)
{
    mergeUsage(readUsage(m_kind, event.value(QStringLiteral("usage"))));
    QString text;
    for (const QJsonValue &choice : event.value(QStringLiteral("choices")).toArray()) {
        if (choice[QStringLiteral("index")].toInt() != 0)
            continue;
        const QString reason = choice[QStringLiteral("finish_reason")].toString();
        if (!reason.isEmpty())
            m_finishReason = reason;
        // Some servers send one complete message instead of deltas.
        const QJsonValue delta = choice[QStringLiteral("delta")].isObject()
            ? choice[QStringLiteral("delta")]
            : choice[QStringLiteral("message")];
        text += delta[QStringLiteral("content")].toString();
        int position = 0;
        for (const QJsonValue &call : delta[QStringLiteral("tool_calls")].toArray()) {
            const QJsonValue function = call[QStringLiteral("function")];
            addCall(call[QStringLiteral("index")].toInt(position),
                    call[QStringLiteral("id")].toString(),
                    function[QStringLiteral("name")].toString(),
                    function[QStringLiteral("arguments")].toString());
            ++position;
        }
    }
    return text;
}

QString StreamReader::consumeResponses(const QJsonObject &event)
{
    const QString type = event.value(QStringLiteral("type")).toString();
    const int index = event.value(QStringLiteral("output_index")).toInt();
    if (type == QLatin1String("response.output_text.delta"))
        return event.value(QStringLiteral("delta")).toString();
    if (type == QLatin1String("response.output_item.added")) {
        const QJsonValue item = event.value(QStringLiteral("item"));
        if (item[QStringLiteral("type")].toString() == QLatin1String("function_call"))
            addCall(index, item[QStringLiteral("call_id")].toString(),
                    item[QStringLiteral("name")].toString(),
                    item[QStringLiteral("arguments")].toString());
    } else if (type == QLatin1String("response.function_call_arguments.delta")) {
        addCall(index, QString(), QString(), event.value(QStringLiteral("delta")).toString());
    } else if (type == QLatin1String("response.completed")
               || type == QLatin1String("response.incomplete")) {
        const QJsonValue response = event.value(QStringLiteral("response"));
        mergeUsage(readUsage(m_kind, response[QStringLiteral("usage")]));
        m_providerItems = response[QStringLiteral("output")].toArray();
        m_finishReason = type.mid(int(qstrlen("response.")));
        m_done = true;
    } else if (type == QLatin1String("response.failed") || type == QLatin1String("error")) {
        QString message =
            errorText(event.value(QStringLiteral("response"))[QStringLiteral("error")]);
        if (message.isEmpty())
            message = event.value(QStringLiteral("message")).toString();
        m_error = message.isEmpty() ? QStringLiteral("The OpenAI response failed.")
                                    : providerStopped(message);
    }
    return {};
}

QString StreamReader::consumeAnthropic(const QJsonObject &event)
{
    const QString type = event.value(QStringLiteral("type")).toString();
    const int index = event.value(QStringLiteral("index")).toInt();
    if (type == QLatin1String("message_start")) {
        mergeUsage(readUsage(m_kind,
                             event.value(QStringLiteral("message"))[QStringLiteral("usage")]));
    } else if (type == QLatin1String("content_block_start")) {
        const QJsonValue block = event.value(QStringLiteral("content_block"));
        if (block[QStringLiteral("type")].toString() == QLatin1String("tool_use"))
            addCall(index, block[QStringLiteral("id")].toString(),
                    block[QStringLiteral("name")].toString(), QString());
    } else if (type == QLatin1String("content_block_delta")) {
        const QJsonValue delta = event.value(QStringLiteral("delta"));
        const QString deltaType = delta[QStringLiteral("type")].toString();
        if (deltaType == QLatin1String("text_delta"))
            return delta[QStringLiteral("text")].toString();
        if (deltaType == QLatin1String("input_json_delta"))
            addCall(index, QString(), QString(), delta[QStringLiteral("partial_json")].toString());
    } else if (type == QLatin1String("message_delta")) {
        const QString reason =
            event.value(QStringLiteral("delta"))[QStringLiteral("stop_reason")].toString();
        if (!reason.isEmpty())
            m_finishReason = reason;
        mergeUsage(readUsage(m_kind, event.value(QStringLiteral("usage"))));
    } else if (type == QLatin1String("message_stop")) {
        m_done = true;
    }
    return {};
}

QJsonObject &StreamReader::geminiStep(int index, const char *type)
{
    if (!m_steps.contains(index))
        m_steps.insert(index, {{QStringLiteral("type"), QLatin1String(type)}});
    return m_steps[index];
}

QString StreamReader::consumeGemini(const QJsonObject &event)
{
    const QString eventType = event.value(QStringLiteral("event_type")).toString();
    const int index = event.value(QStringLiteral("index")).toInt();

    if (eventType == QLatin1String("step.start")) {
        QJsonObject step = event.value(QStringLiteral("step")).toObject();
        const QString type = step.value(QStringLiteral("type")).toString();
        QString text;
        if (type == QLatin1String("function_call")) {
            const QString id = step.value(QStringLiteral("id"))
                                   .toString(QStringLiteral("call_%1").arg(index));
            step.insert(QStringLiteral("id"), id);
            QString arguments;
            const QJsonValue value = step.value(QStringLiteral("arguments"));
            if (value.isString() || !value.toObject().isEmpty()) {
                arguments = argumentsText(value);
                m_argumentsFromStart.append(index);
            }
            addCall(index, id, step.value(QStringLiteral("name")).toString(), arguments);
        } else if (type == QLatin1String("model_output")) {
            for (const QJsonValue &block : step.value(QStringLiteral("content")).toArray())
                text += block[QStringLiteral("text")].toString();
        }
        m_steps.insert(index, step);
        return text;
    }

    if (eventType == QLatin1String("step.delta")) {
        const QJsonValue delta = event.value(QStringLiteral("delta"));
        const QString type = delta[QStringLiteral("type")].toString();
        if (type == QLatin1String("text")) {
            const QString text = delta[QStringLiteral("text")].toString();
            geminiStep(index, "model_output");
            m_stepText[index] += text;
            return text;
        }
        if (type == QLatin1String("arguments") || type == QLatin1String("arguments_delta")) {
            if (m_argumentsFromStart.contains(index))
                return {};
            for (const char *key : {"partial_arguments", "arguments_delta", "arguments"}) {
                const QJsonValue partial = delta[QLatin1String(key)];
                if (partial.isString()) {
                    m_stepArguments[index] += partial.toString();
                    addCall(index, QString(), QString(), partial.toString());
                    break;
                }
            }
        } else if (type == QLatin1String("thought_signature")) {
            geminiStep(index, "thought")
                .insert(QStringLiteral("signature"), delta[QStringLiteral("signature")]);
        } else if (type == QLatin1String("thought_summary")) {
            QJsonObject &step = geminiStep(index, "thought");
            QJsonArray summary = step.value(QStringLiteral("summary")).toArray();
            summary.append(delta[QStringLiteral("content")]);
            step.insert(QStringLiteral("summary"), summary);
        }
        return {};
    }

    if (eventType == QLatin1String("step.stop")) {
        commitGeminiText(index);
        if (m_stepArguments.contains(index))
            m_steps[index].insert(QStringLiteral("arguments"),
                                  argumentsObject(m_stepArguments.take(index)));
        m_providerItems = geminiSteps();
    } else if (eventType == QLatin1String("interaction.completed")) {
        const QJsonValue interaction = event.value(QStringLiteral("interaction"));
        for (const int pending : m_stepText.keys())
            commitGeminiText(pending);
        const QJsonArray streamed = geminiSteps();
        const QJsonArray returned = modelSteps(interaction[QStringLiteral("steps")].toArray());
        // The final list is only trusted when it holds exactly the calls that
        // were streamed, since those are the ones that will be run.
        m_providerItems =
            !returned.isEmpty() && functionCallIds(returned) == functionCallIds(streamed) ? returned
                                                                                          : streamed;
        m_finishReason = interaction[QStringLiteral("status")].toString();
        mergeUsage(readUsage(m_kind, interaction[QStringLiteral("usage")]));
        m_done = true;
    }
    return {};
}

void StreamReader::commitGeminiText(int index)
{
    if (!m_stepText.contains(index))
        return;
    QString text = m_stepText.take(index);
    QJsonObject &step = m_steps[index];
    QJsonArray content = step.value(QStringLiteral("content")).toArray();
    if (!content.isEmpty()) {
        const QJsonValue last = content.at(content.size() - 1);
        if (last[QStringLiteral("type")].toString() == QLatin1String("text")) {
            text.prepend(last[QStringLiteral("text")].toString());
            content.removeLast();
        }
    }
    content.append(plainText(text));
    step.insert(QStringLiteral("content"), content);
}

QJsonArray StreamReader::geminiSteps() const
{
    QJsonArray steps;
    for (const QJsonObject &step : m_steps)
        steps.append(step);
    return steps;
}

Completion StreamReader::completion() const
{
    Completion completion;
    completion.error = m_error;
    completion.text = m_text;
    completion.finishReason = m_finishReason;
    completion.usage = m_usage;
    completion.providerItems = m_providerItems;
    for (const PartialCall &call : m_calls)
        completion.toolCalls.append({call.id, call.name, call.arguments});
    if (m_kind == ProviderKind::OpenAI && !m_providerItems.isEmpty()) {
        // These items are replayed next round, so their calls are the ones to run.
        QString text;
        QList<ToolCall> calls;
        readResponsesItems(m_providerItems, text, calls);
        if (completion.text.isEmpty())
            completion.text = text;
        if (!calls.isEmpty())
            completion.toolCalls = calls;
    }
    if (completion.error.isEmpty() && completion.text.isEmpty() && completion.toolCalls.isEmpty())
        completion.error = QStringLiteral("The provider returned an empty reply.");
    return completion;
}

QJsonObject configurationToJson(const Configuration &cfg)
{
    return QJsonObject{
        {QStringLiteral("id"), cfg.id},
        {QStringLiteral("name"), cfg.name},
        {QStringLiteral("provider"), providerInfo(cfg.provider).id},
        {QStringLiteral("endpoint"), cfg.endpoint},
        {QStringLiteral("model"), cfg.model},
        {QStringLiteral("allowInsecureHTTP"), cfg.allowInsecureHTTP},
        {QStringLiteral("anthropicWorkspaceID"), cfg.anthropicWorkspaceID},
        {QStringLiteral("maxToolCallRounds"), cfg.maxToolCallRounds},
    };
}

Configuration configurationFromJson(const QJsonObject &object)
{
    Configuration cfg;
    cfg.id = object.value(QStringLiteral("id")).toString();
    cfg.name = object.value(QStringLiteral("name")).toString();
    bool ok = false;
    cfg.provider = providerKindFromId(object.value(QStringLiteral("provider")).toString(), &ok);
    if (!ok)
        cfg.provider = ProviderKind::OpenAI;
    cfg.endpoint = object.value(QStringLiteral("endpoint")).toString();
    cfg.model = object.value(QStringLiteral("model")).toString();
    cfg.allowInsecureHTTP = object.value(QStringLiteral("allowInsecureHTTP")).toBool();
    cfg.anthropicWorkspaceID = object.value(QStringLiteral("anthropicWorkspaceID")).toString();
    cfg.maxToolCallRounds = object.value(QStringLiteral("maxToolCallRounds"))
                                .toInt(Configuration::kDefaultMaxToolCallRounds);
    return cfg;
}

} // namespace ai
