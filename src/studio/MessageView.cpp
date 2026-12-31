#include "MessageView.h"

#include "StudioIcons.h"
#include "StudioPaneComponents.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QTimer>

namespace Studio {

namespace {

QVBoxLayout *column(QWidget *widget, int spacing)
{
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return layout;
}

QHBoxLayout *row(QWidget *widget, int spacing)
{
    auto *layout = new QHBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return layout;
}

// A spinner while the step runs, a check once it is done.
class StepHeading : public QAbstractButton
{
public:
    explicit StepHeading(QWidget *parent = nullptr) : QAbstractButton(parent), m_spinner(new Spinner(12, this))
    {
        setFixedHeight(Metrics::compactSize);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
        m_spinner->move(1, (height() - 12) / 2);
    }
    void setState(const QString &text, bool active, bool expandable)
    {
        setText(text);
        setAccessibleName(text);
        m_active = active;
        m_spinner->setVisible(active);
        setCheckable(expandable);
        setFocusPolicy(expandable ? Qt::StrongFocus : Qt::NoFocus);
        setCursor(expandable ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QSize sizeHint() const override { return {80, Metrics::compactSize}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        if (!m_active)
            paintIcon(p, QPointF(0, (height() - kChatGlyph) / 2), QStringLiteral("circle-check"), c.tertiary, kChatGlyph);
        p.setFont(Typography::ui(Typography::body, m_active ? QFont::Medium : QFont::Normal));
        p.setPen(m_active || (isCheckable() && (underMouse() || hasFocus())) ? c.ink : c.secondary);
        const int left = kChatGlyph + 8;
        const int room = width() - left - (isCheckable() ? 20 : 0);
        const QString shown = p.fontMetrics().elidedText(text(), Qt::ElideRight, room);
        p.drawText(QRect(left, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
        if (isCheckable())
            paintIcon(p, QPointF(left + p.fontMetrics().horizontalAdvance(shown) + 8, (height() - 12) / 2),
                      isChecked() ? QStringLiteral("chevron") : QStringLiteral("chevron-right"), c.tertiary, 12);
    }

private:
    Spinner *m_spinner;
    bool m_active = false;
};

int indentOf(const QString &line)
{
    int width = 0;
    for (const QChar c : line) {
        if (c != u' ' && c != u'\t')
            break;
        width += c == u'\t' ? 4 : 1;
    }
    return width;
}

// Every indent seen so far is one level, so lists indented by two and by four
// spaces nest alike.
int depthFor(int indent, QList<int> &levels)
{
    while (!levels.isEmpty() && indent < levels.last())
        levels.removeLast();
    if (levels.isEmpty() || levels.last() != indent)
        levels.append(indent);
    return int(levels.size()) - 1;
}

} // namespace

// ---------------------------------------------------------------------- prose

QList<ProseBlock> ProseBlock::parse(const QString &source)
{
    static const QRegularExpression bullet(QStringLiteral("^[-*+] +(\\S.*)$"));
    static const QRegularExpression number(QStringLiteral("^(\\d{1,3})[.)] +(\\S.*)$"));
    static const QRegularExpression heading(QStringLiteral("^#{1,6} +(.+?)(?: +#+)?$"));
    static const QRegularExpression fence(QStringLiteral("^(`{3,}|~{3,})[^`]*$"));
    static const QString bullets = QStringLiteral("•◦▪");

    QList<ProseBlock> blocks;
    QStringList paragraph;
    QList<int> levels;
    bool afterItem = false;
    const auto flush = [&] {
        const QString text = paragraph.join(u'\n').trimmed();
        paragraph.clear();
        if (!text.isEmpty())
            blocks.append({Paragraph, text});
    };

    const QStringList lines = source.split(u'\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines[i].trimmed();
        if (line.isEmpty()) {
            flush();
            // A blank line between items doesn't end their list.
            afterItem = false;
            continue;
        }
        if (const auto open = fence.match(line); open.hasMatch()) {
            flush();
            const QString closing = open.captured(1);
            const int indent = indentOf(lines[i]);
            QStringList code;
            while (++i < lines.size() && !(lines[i].trimmed().startsWith(closing)
                                           && lines[i].trimmed().count(closing[0]) == lines[i].trimmed().size()))
                code.append(lines[i].mid(qMin(indent, indentOf(lines[i]))));
            blocks.append({Code, code.join(u'\n')});
            afterItem = false;
            continue;
        }
        if (const auto match = heading.match(line); match.hasMatch()) {
            flush();
            blocks.append({Heading, match.captured(1)});
            levels.clear();
            afterItem = false;
            continue;
        }
        const auto dot = bullet.match(line);
        const auto counted = number.match(line);
        if (dot.hasMatch() || counted.hasMatch()) {
            flush();
            const int depth = depthFor(indentOf(lines[i]), levels);
            if (dot.hasMatch())
                blocks.append({Item, dot.captured(1), QString(bullets[qMin(depth, 2)]), depth});
            else
                blocks.append({Item, counted.captured(2), counted.captured(1) + u'.', depth});
            afterItem = true;
            continue;
        }
        if (afterItem && indentOf(lines[i]) > 0) {
            blocks.last().text += u' ' + line;
            continue;
        }
        afterItem = false;
        levels.clear();
        paragraph.append(line);
    }
    flush();
    return blocks;
}

ProseView::ProseView(QWidget *parent) : QWidget(parent)
{
    m_layout = column(this, Spacing::control);
}

void ProseView::setText(const QString &text)
{
    const QList<ProseBlock> blocks = ProseBlock::parse(text);
    qsizetype same = 0;
    while (same < blocks.size() && same < m_blocks.size() && blocks[same].kind == m_blocks[same].kind
           && blocks[same].marker == m_blocks[same].marker && blocks[same].depth == m_blocks[same].depth)
        ++same;
    while (m_rows.size() > same) {
        delete m_rows.takeLast();
        m_texts.removeLast();
    }
    for (qsizetype i = same; i < blocks.size(); ++i) {
        const ProseBlock &block = blocks[i];
        auto *view = new SelectableText;
        QWidget *line = view;
        if (block.kind == ProseBlock::Item) {
            line = new QWidget;
            auto *layout = row(line, 6);
            layout->setContentsMargins(block.depth * 14, 0, 0, 0);
            auto *marker = new SelectableText(&Palette::secondary);
            marker->setTextInteractionFlags(Qt::NoTextInteraction);
            marker->setPlain(block.marker);
            // Numbers share a column, so the text beside them lines up.
            const bool numbered = block.marker.front().isDigit();
            const int digits = QFontMetrics(Typography::ui(Typography::body)).horizontalAdvance(QStringLiteral("0."));
            marker->setFixedWidth(qMax(numbered ? digits + 1 : 11, marker->sizeHint().width()));
            layout->addWidget(marker, 0, Qt::AlignTop);
            layout->addWidget(view, 1, Qt::AlignTop);
        } else if (block.kind == ProseBlock::Code) {
            line = new Surface(&Palette::codeBlock, &Palette::codeBlockBorder);
            auto *layout = row(line, 0);
            layout->setContentsMargins(10, 8, 10, 8);
            layout->addWidget(view);
        }
        m_layout->addWidget(line);
        m_rows.append(line);
        m_texts.append(view);
    }
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        if (blocks[i].kind == ProseBlock::Code)
            m_texts[i]->setCode(blocks[i].text);
        else
            m_texts[i]->setMarkdown(blocks[i].text, blocks[i].kind == ProseBlock::Heading);
    }
    m_blocks = blocks;
}

// ----------------------------------------------------------------- activities

ActivityGroup::ActivityGroup(QWidget *parent) : QWidget(parent), m_header(new StepHeading)
{
    column(this, Spacing::detail)->addWidget(m_header);
    connect(m_header, &QAbstractButton::toggled, this, &ActivityGroup::rebuildDetails);
}

QString ActivityGroup::heading(const QStringList &activities, bool active)
{
    if (active)
        return activities.isEmpty() ? tr("Working…") : activities.last();
    return activities.size() == 1 ? tr("1 tool call") : tr("%1 tool calls").arg(activities.size());
}

void ActivityGroup::setActivities(const QStringList &activities, bool active)
{
    // The running step is the heading itself.
    const QStringList details = active ? activities.mid(0, activities.size() - 1) : activities;
    if (m_active && !active)
        m_header->setChecked(false);
    m_active = active;
    static_cast<StepHeading *>(m_header)->setState(heading(activities, active), active, !details.isEmpty());
    if (details == m_details)
        return;
    m_details = details;
    rebuildDetails();
}

void ActivityGroup::rebuildDetails()
{
    delete std::exchange(m_list, nullptr);
    if (!m_header->isChecked() || m_details.isEmpty())
        return;
    m_list = new QWidget;
    auto *layout = column(m_list, Spacing::detail);
    layout->setContentsMargins(kChatGlyph + 8, 0, 0, 0);
    for (const QString &detail : std::as_const(m_details)) {
        auto *line = new QWidget;
        auto *cells = row(line, 8);
        auto *mark = new QWidget;
        auto *markBox = column(mark, 0);
        markBox->setContentsMargins(0, 3, 0, 0);
        markBox->addWidget(new IconView(QStringLiteral("check"), &Palette::tertiary, 12));
        cells->addWidget(mark, 0, Qt::AlignTop);
        auto *text = new SelectableText(&Palette::secondary, Typography::small);
        text->setPlain(detail);
        cells->addWidget(text, 1, Qt::AlignTop);
        layout->addWidget(line);
    }
    static_cast<QVBoxLayout *>(this->layout())->addWidget(m_list);
}

// ------------------------------------------------------------------- messages

MessageView::MessageView(const ai::Workspace *workspace, QWidget *parent) : QWidget(parent), m_workspace(workspace)
{
    m_layout = column(this, 0);
}

QList<MessageView::Run> MessageView::runs(const ai::Message &message)
{
    QList<Run> runs;
    for (const ai::MessagePart &part : message.parts) {
        if (part.kind == ai::MessagePart::Context)
            continue;
        if (part.kind == ai::MessagePart::Prose)
            runs.append({true, part.text, {}});
        else if (!runs.isEmpty() && !runs.last().isProse)
            runs.last().activities.append(part.text);
        else
            runs.append({false, {}, {part.text}});
    }
    return runs;
}

void MessageView::setMessage(const ai::Message &message, const MessageOptions &options)
{
    m_id = message.id;
    m_isUser = message.role == ai::Message::User;
    m_options = options;
    if (m_isUser)
        showUser(message);
    else
        showReply(message);
}

void MessageView::showUser(const ai::Message &message)
{
    QString key = QString::number(m_options.canRemoveAttachments && !message.attachmentIds.isEmpty());
    for (const QUuid &id : message.attachmentIds)
        key += id.toString();
    if (m_outcome && key == m_outcomeKey)
        return;
    m_outcomeKey = key;
    delete m_outcome;
    m_outcome = new QWidget;
    m_layout->addWidget(m_outcome);
    auto *layout = column(m_outcome, 6);
    layout->setContentsMargins(32, 0, 0, 0);

    const QList<ai::Attachment> attachments = m_workspace->attachments(message.attachmentIds);
    if (!attachments.isEmpty()) {
        auto *chips = new QWidget;
        chips->setAccessibleName(tr("%1 attached files").arg(attachments.size()));
        auto *flow = new FlowLayout(0, 6, 6);
        flow->setAlignment(Qt::AlignRight);
        chips->setLayout(flow);
        for (const ai::Attachment &attachment : attachments) {
            auto *chip = new AttachmentChip(attachment, attachment.isImage() ? m_workspace->imageData(attachment) : QByteArray(),
                                            m_options.canRemoveAttachments ? tr("Remove from this chat") : QString());
            connect(chip, &AttachmentChip::removed, this, [this, id = attachment.id] { emit removeAttachmentRequested(id); });
            flow->addWidget(chip);
        }
        layout->addWidget(chips);
    }
    auto *line = new QWidget;
    auto *cells = row(line, 0);
    auto *bubble = new Surface(&Palette::selected);
    auto *inside = row(bubble, 0);
    inside->setContentsMargins(13, 8, 13, 8);
    auto *text = new SelectableText;
    text->setPlain(message.text());
    text->setAccessibleName(tr("You said"));
    inside->addWidget(text);
    cells->addStretch(1);
    cells->addWidget(bubble);
    layout->addWidget(line);
}

void MessageView::showReply(const ai::Message &message)
{
    m_layout->setSpacing(Spacing::group);
    const bool streaming = message.status == ai::Message::Streaming;
    const QList<Run> now = message.isRestoration() ? QList<Run>() : runs(message);

    qsizetype same = 0;
    while (same < now.size() && same < m_runs.size()
           && now[same].isProse == bool(qobject_cast<ProseView *>(m_runs[same])))
        ++same;
    while (m_runs.size() > same)
        delete m_runs.takeLast();
    for (qsizetype i = same; i < now.size(); ++i) {
        QWidget *view = now[i].isProse ? static_cast<QWidget *>(new ProseView) : new ActivityGroup;
        m_layout->insertWidget(int(i), view);
        m_runs.append(view);
    }
    for (qsizetype i = 0; i < now.size(); ++i) {
        if (auto *prose = qobject_cast<ProseView *>(m_runs[i]))
            prose->setText(now[i].prose);
        else
            static_cast<ActivityGroup *>(m_runs[i])
                ->setActivities(now[i].activities, streaming && i == now.size() - 1);
    }

    const bool thinking = streaming && now.isEmpty();
    if (thinking && !m_thinking) {
        auto *heading = new StepHeading;
        heading->setState(tr("Thinking…"), true, false);
        m_thinking = heading;
        m_layout->addWidget(m_thinking);
    } else if (!thinking) {
        delete std::exchange(m_thinking, nullptr);
    }

    const ai::ChangeSummary change = message.change.value_or(ai::ChangeSummary());
    const bool hasChange = change.insertions || change.deletions;
    const QString key = QStringList{QString::number(int(message.status)), message.failure,
                                    QString::number(change.insertions), QString::number(change.deletions),
                                    QString::number(m_options.canRetry | m_options.canContinue << 1
                                                    | m_options.canReview << 2 | m_options.canHighlight << 3
                                                    | m_options.isHighlighted << 4 | m_options.canRevert << 5)}
                            .join(QChar(1));
    if (key == m_outcomeKey)
        return;
    m_outcomeKey = key;
    // A button here may be what led to this call.
    if (m_outcome) {
        m_outcome->hide();
        m_layout->removeWidget(m_outcome);
        m_outcome->deleteLater();
        m_outcome = nullptr;
    }
    if (streaming)
        return;
    m_outcome = new QWidget;
    auto *layout = column(m_outcome, Spacing::group);
    if (message.isRestoration()) {
        auto *line = new QWidget;
        auto *cells = row(line, 8);
        cells->addWidget(new IconView(QStringLiteral("restore"), &Palette::secondary));
        cells->addWidget(new Text(tr("Restored an earlier version"), &Palette::secondary), 1);
        layout->addWidget(line);
    } else {
        if (message.hasVisibleText()) {
            auto *copy = new QuietButton(QStringLiteral("copy"), tr("Copy reply"), tr("Copy this reply as Markdown"));
            connect(copy, &QAbstractButton::clicked, copy, [copy, text = message.text()] {
                QGuiApplication::clipboard()->setText(text);
                copy->setContent(QStringLiteral("check"), tr("Copied"), {});
                copy->setTint(&Palette::added);
                QTimer::singleShot(1400, copy, [copy] {
                    copy->setContent(QStringLiteral("copy"), tr("Copy reply"), tr("Copy this reply as Markdown"));
                    copy->setTint(&Palette::secondary);
                });
            });
            auto *line = new QWidget;
            auto *cells = row(line, 0);
            copy->setFlush(true);
            cells->addWidget(copy);
            cells->addStretch(1);
            layout->addWidget(line);
        }
        if (hasChange)
            layout->addWidget(changeCard(change));
        if (message.status == ai::Message::Stopped) {
            auto *line = new QWidget;
            auto *cells = row(line, 6);
            cells->addWidget(new IconView(QStringLiteral("player-stop"), &Palette::secondary, kChatGlyph));
            cells->addWidget(new Text(tr("Stopped"), &Palette::secondary, Typography::small), 1);
            layout->addWidget(line);
        }
        if (!message.failure.isEmpty())
            layout->addWidget(failureCard(message));
    }
    m_layout->addWidget(m_outcome);
    if (layout->isEmpty())
        m_outcome->hide();
}

QWidget *MessageView::changeCard(const ai::ChangeSummary &change)
{
    auto *card = new Surface(&Palette::page, &Palette::line);
    auto *layout = column(card, 0);
    auto *summary = new QWidget;
    auto *lines = column(summary, Spacing::detail);
    lines->setContentsMargins(Metrics::paneGutter, Spacing::group, Metrics::paneGutter, Spacing::group);
    lines->addWidget(new Text(m_options.canReview ? tr("Changes") : tr("Earlier changes"), &Palette::ink,
                              Typography::rowTitle, QFont::Medium));
    auto *counts = new QWidget;
    auto *cells = row(counts, 8);
    auto *numbers = new ChangeCounts;
    numbers->setCounts(change.insertions, change.deletions);
    cells->addWidget(numbers);
    cells->addWidget(new Text(tr("lines changed"), &Palette::secondary, Typography::small), 1);
    lines->addWidget(counts);
    layout->addWidget(summary);
    if (!m_options.canReview)
        return card;

    layout->addWidget(new Hairline);
    auto *actions = new QWidget;
    auto *buttons = row(actions, Spacing::detail);
    buttons->setContentsMargins(8, 6, 8, 6);
    const QUuid id = change.checkpointId;
    const auto add = [&](const QString &icon, const QString &title, const QString &help) {
        auto *button = new QuietButton(icon, title, help);
        buttons->addWidget(button, 1);
        return button;
    };
    if (m_options.canHighlight) {
        const bool shown = m_options.isHighlighted;
        auto *show = add(shown ? QStringLiteral("eye-off") : QStringLiteral("eye"), shown ? tr("Hide") : tr("Show"),
                         shown ? tr("Hide the highlighted changes") : tr("Highlight the changes in the document"));
        show->setCheckable(true);
        show->setChecked(shown);
        connect(show, &QAbstractButton::clicked, this, [this, id] { emit highlightRequested(id); });
    }
    auto *review = add(QStringLiteral("arrows-diff"), tr("Review"), tr("Review this version"));
    connect(review, &QAbstractButton::clicked, this, [this, id] { emit reviewRequested(id); });
    if (m_options.canRevert) {
        auto *revert = add(QStringLiteral("undo"), tr("Revert"), tr("Undo this change"));
        connect(revert, &QAbstractButton::clicked, this, [this, id] { emit revertRequested(id); });
    }
    layout->addWidget(actions);
    return card;
}

QWidget *MessageView::failureCard(const ai::Message &message)
{
    auto *card = new Surface(&Palette::removedSoft);
    auto *layout = column(card, 10);
    layout->setContentsMargins(12, 12, 12, 12);
    auto *reason = new QWidget;
    auto *cells = row(reason, 8);
    cells->addWidget(new IconView(QStringLiteral("alert-triangle"), &Palette::removed), 0, Qt::AlignTop);
    auto *text = new SelectableText(&Palette::ink, Typography::small);
    text->setPlain(message.failure);
    cells->addWidget(text, 1, Qt::AlignTop);
    layout->addWidget(reason);
    if (!m_options.canRetry && !m_options.canContinue && !message.roundLimit)
        return card;

    auto *actions = new QWidget;
    auto *line = row(actions, 8);
    line->setContentsMargins(24, 0, 0, 0);
    if (message.roundLimit)
        line->addWidget(new Text(tr("%1 of %2 rounds").arg(message.roundLimit->completed).arg(message.roundLimit->maximum),
                                 &Palette::secondary, Typography::caption));
    line->addStretch(1);
    if (m_options.canContinue) {
        auto *more = new QuietButton(QStringLiteral("refresh"), tr("Continue"), tr("Let the assistant keep working"));
        more->setTint(&Palette::accent);
        more->setMenuArrow(true);
        connect(more, &QAbstractButton::clicked, this, [this, more] {
            auto *menu = new QMenu(more);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            for (const int rounds : {5, 10, 20})
                menu->addAction(tr("%1 more rounds").arg(rounds), this, [this, rounds] { emit continueRequested(rounds); });
            menu->popup(more->mapToGlobal(QPoint(0, more->height() + 4)));
        });
        line->addWidget(more);
    } else if (m_options.canRetry) {
        auto *retry = new ActionButton(tr("Retry"), ActionButton::Secondary, QStringLiteral("refresh"));
        retry->setCompact(true);
        connect(retry, &QAbstractButton::clicked, this, &MessageView::retryRequested);
        line->addWidget(retry);
    }
    layout->addWidget(actions);
    return card;
}

} // namespace Studio
