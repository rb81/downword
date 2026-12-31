#include "ContextBudget.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QLocale>

#include <limits>

namespace ai {

namespace {

qint64 jsonBytes(const QString &text)
{
    qint64 bytes = text.toUtf8().size() + 2;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        if (u == '"' || u == '\\' || u == '\n' || u == '\r' || u == '\t' || u == '\b' || u == '\f')
            ++bytes;
        else if (u < 0x20)
            bytes += 5;
    }
    return bytes;
}

} // namespace

int ContextBudget::completionReserve() const
{
    return qMin(maxCompletionTokens, qMax(1024, contextWindow / 4));
}

int ContextBudget::textTokens(const QString &text)
{
    return int(qMax<qint64>(1, (text.toUtf8().size() + 2) / 3));
}

int ContextBudget::imageTokens(int width, int height)
{
    const int patches = qMax(1, ((width + 31) / 32) * ((height + 31) / 32));
    return qMax(1024, (patches * 3 + 1) / 2);
}

int ContextBudget::validate(const QList<ChatMessage> &messages, const QList<ToolDefinition> &tools,
                            QString *error) const
{
    qint64 prompt = 512;
    qint64 images = 0;
    qint64 imageTotal = 0;
    for (const ChatMessage &message : messages) {
        prompt += message.role.size() + 128 + jsonBytes(message.content);
        for (const ContentPart &part : message.parts) {
            prompt += 64 + jsonBytes(part.text) + jsonBytes(part.mediaType);
            if (part.kind == ContentPart::Image) {
                images += ((part.imageData.size() + 2) / 3) * 4;
                imageTotal += imageTokens(part.width > 0 ? part.width : 2048,
                                          part.height > 0 ? part.height : 2048);
            }
        }
        for (const ToolCall &call : message.toolCalls)
            prompt += 136 + jsonBytes(call.id) + jsonBytes(call.name) + jsonBytes(call.arguments);
        prompt += jsonBytes(message.toolCallId);
        if (!message.providerItems.isEmpty())
            prompt += QJsonDocument(message.providerItems).toJson(QJsonDocument::Compact).size();
    }
    for (const ToolDefinition &tool : tools)
        prompt += 128 + jsonBytes(tool.name) + jsonBytes(tool.description)
            + QJsonDocument(tool.parameters).toJson(QJsonDocument::Compact).size();

    const QLocale locale;
    if (prompt + images > kMaxRequestBytes) {
        *error = QCoreApplication::translate(
                     "AIContext",
                     "The AI request is about %1, above the app's %2 request limit. Remove some "
                     "attachments or send fewer files and images at once.")
                     .arg(locale.formattedDataSize(prompt + images),
                          locale.formattedDataSize(kMaxRequestBytes));
        return -1;
    }
    const qint64 estimate = (prompt + 2) / 3 + imageTotal;
    if (estimate > availablePromptTokens()) {
        *error = QCoreApplication::translate(
                     "AIContext",
                     "The AI request needs about %1 input tokens, but only %2 are available in "
                     "this model's %3-token context window. Narrow the request, select a model "
                     "with a larger context window, or set a custom context window for this model "
                     "in AI settings if it's larger than detected.")
                     .arg(locale.toString(estimate), locale.toString(availablePromptTokens()),
                          locale.toString(contextWindow));
        return -1;
    }
    return int(estimate);
}

} // namespace ai
