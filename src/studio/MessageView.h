#pragma once

#include "AssistantControls.h"
#include "ai/Workspace.h"

#include <QSet>

class QVBoxLayout;

namespace Studio {

// One paragraph, heading, list item or code block of a reply.
struct ProseBlock
{
    enum Kind { Paragraph, Heading, Item, Code };
    Kind kind = Paragraph;
    QString text;
    QString marker = {}; // “•” or “3.”
    int depth = 0;

    static QList<ProseBlock> parse(const QString &source);
    bool operator==(const ProseBlock &) const = default;
};

// A reply as it grows. Blocks that didn't change are left alone, so selected
// text stays selected while more arrives.
class ProseView : public QWidget
{
    Q_OBJECT
public:
    explicit ProseView(QWidget *parent = nullptr);
    void setText(const QString &text);

private:
    QList<ProseBlock> m_blocks;
    QList<SelectableText *> m_texts;
    QList<QWidget *> m_rows;
    QVBoxLayout *m_layout;
};

// Consecutive tool calls behind one line: what is happening now, and
// afterwards how many there were.
class ActivityGroup : public QWidget
{
    Q_OBJECT
public:
    explicit ActivityGroup(QWidget *parent = nullptr);
    void setActivities(const QStringList &activities, bool active);
    static QString heading(const QStringList &activities, bool active);

private:
    void rebuildDetails();
    QStringList m_details;
    bool m_active = false;
    QAbstractButton *m_header;
    QWidget *m_list = nullptr;
};

struct MessageOptions
{
    bool canRemoveAttachments = false;
    bool canRetry = false;
    bool canContinue = false;
    bool canReview = false;
    bool canHighlight = false;
    bool isHighlighted = false;
    bool canRevert = false;
    bool operator==(const MessageOptions &) const = default;
};

class MessageView : public QWidget
{
    Q_OBJECT
public:
    explicit MessageView(const ai::Workspace *workspace, QWidget *parent = nullptr);
    void setMessage(const ai::Message &message, const MessageOptions &options);
    QUuid messageId() const { return m_id; }
    bool isFromUser() const { return m_isUser; }

    // What a reply is made of, in order. What the model was shown is left out.
    struct Run
    {
        bool isProse = false;
        QString prose;
        QStringList activities;
    };
    static QList<Run> runs(const ai::Message &message);

signals:
    void retryRequested();
    void continueRequested(int rounds);
    void reviewRequested(const QUuid &checkpointId);
    void highlightRequested(const QUuid &checkpointId);
    void revertRequested(const QUuid &checkpointId);
    void removeAttachmentRequested(const QUuid &attachmentId);

private:
    void showUser(const ai::Message &message);
    void showReply(const ai::Message &message);
    QWidget *changeCard(const ai::ChangeSummary &change);
    QWidget *failureCard(const ai::Message &message);

    const ai::Workspace *m_workspace;
    QUuid m_id;
    bool m_isUser = false;
    MessageOptions m_options;
    QVBoxLayout *m_layout;
    QWidget *m_thinking = nullptr;
    QList<QWidget *> m_runs;
    QWidget *m_outcome = nullptr;
    QString m_outcomeKey;
};

} // namespace Studio
