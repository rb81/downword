#pragma once

#include "ai/ChatClient.h"

#include <QJsonDocument>
#include <QJsonObject>

// Answers from a script instead of the network.
class ScriptedClient : public ai::ChatClient
{
public:
    QList<ai::Completion> script;
    QList<QList<ai::ChatMessage>> requests;
    bool hold = false; // leaves requests unanswered until answer()

    void stream(const ai::Configuration &, const QString &, const QList<ai::ChatMessage> &messages,
                const QList<ai::ToolDefinition> &, int) override
    {
        requests.append(messages);
        if (!hold)
            answer();
    }
    void answer()
    {
        if (script.isEmpty()) {
            emit failed(QStringLiteral("offline"));
            return;
        }
        const ai::Completion next = script.takeFirst();
        if (!next.text.isEmpty())
            emit contentReceived(next.text);
        emit finished(next);
    }
    void cancel() override {}
};

inline ai::Completion say(const QString &text)
{
    ai::Completion completion;
    completion.text = text;
    completion.finishReason = QStringLiteral("stop");
    return completion;
}

inline ai::Completion edit(int line, const QString &expected, const QString &markdown)
{
    static int calls = 0;
    const QJsonObject arguments{
        {"start", line}, {"end", line}, {"expected", expected}, {"markdown", markdown}};
    ai::Completion completion;
    completion.toolCalls = {ai::ToolCall{QStringLiteral("call-%1").arg(++calls), QStringLiteral("replace_lines"),
                                     QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}};
    completion.finishReason = QStringLiteral("tool_calls");
    return completion;
}
