#pragma once

#include "Session.h"

#include <QHash>

// The isolated draft the assistant edits, and the tools it edits it with.
namespace ai {

struct EditOperation
{
    enum Kind { Replace, Insert, Delete };
    QString id; // the tool call's
    Kind kind;
    int start; // one-based; for Insert, the line to insert after (0: before the first)
    int end;
    QString expected;
    QString markdown;
};

struct Rejection
{
    // Ordered by how much each tells the user.
    enum Kind { None, Conflict, MalformedCall, Structure, Truncated };
    Kind kind = None;
    QString detail; // Structure: the problem, in words meant for the user
};

struct BatchOutcome
{
    QHash<QString, QString> messages; // one per operation id, for the model
    Rejection rejection;
};

class DocumentDraft
{
public:
    explicit DocumentDraft(const QString &markdown = {}) : m_markdown(markdown) {}

    const QString &markdown() const { return m_markdown; }
    int revision() const { return m_revision; }
    int lineCount() const { return int(m_markdown.count(QLatin1Char('\n'))) + 1; }

    // Both return an empty string with *error set when the request is invalid.
    QString readLines(int start, int end, QString *error) const;
    QString search(const QString &pattern, bool caseInsensitive, int offset, int limit,
                   QString *error) const;

    // Line numbers refer to the draft before the batch. Either every
    // operation is applied or none is.
    BatchOutcome apply(const QList<EditOperation> &operations);

private:
    QString m_markdown;
    int m_revision = 0;
};

class DocumentToolExecutor
{
public:
    DocumentToolExecutor(const QString &markdown, const QList<Attachment> &attachments);

    static const QList<ToolDefinition> &definitions();
    static bool isEdit(const QString &toolName);

    const DocumentDraft &draft() const { return m_draft; }

    // Runs a tool that doesn't edit.
    QString execute(const ToolCall &call) const;
    // Decodes an editing call without applying it. False: *failure is the
    // reply for the model and *rejection says why.
    bool prepare(const ToolCall &call, EditOperation *operation, QString *failure,
                 Rejection::Kind *rejection) const;
    BatchOutcome apply(const QList<EditOperation> &operations) { return m_draft.apply(operations); }

private:
    QString listAttachments(int offset, int limit, QString *error) const;
    QString readAttachment(const QString &id, int offset, int limit, QString *error) const;

    DocumentDraft m_draft;
    QList<Attachment> m_attachments;
};

} // namespace ai
