#pragma once

#include "Provider.h"

namespace ai {

// Whether a request fits a model's context window, from byte counts alone:
// tokenizers differ per provider, so estimates err on the high side.
struct ContextBudget
{
    static constexpr qint64 kMaxRequestBytes = 15 * 1024 * 1024;
    // Share of the prompt space at which the agent offers to compact.
    static constexpr double kCompactionThreshold = 0.8;

    int contextWindow;
    int maxCompletionTokens;

    int completionReserve() const;
    int safetyReserve() const { return qMax(1024, contextWindow / 20); }
    int availablePromptTokens() const
    {
        return qMax(0, contextWindow - completionReserve() - safetyReserve());
    }

    // The estimated prompt size, or -1 with *error set when it doesn't fit.
    int validate(const QList<ChatMessage> &messages, const QList<ToolDefinition> &tools,
                 QString *error) const;

    static int textTokens(const QString &text);
    static int imageTokens(int width, int height);
};

} // namespace ai
