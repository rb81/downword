#include "ChatList.h"

#include "StudioPaneComponents.h"
#include "ai/Workspace.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QScrollArea>
#include <QTimer>

namespace Studio {

namespace {

constexpr int kMaximumHeight = 340;

// Its actions take the place of the time while the pointer or focus is on it.
class ChatRow : public PopoverRow
{
public:
    explicit ChatRow(const QString &name) : PopoverRow(name) {}
    QWidget *resting = nullptr;
    QWidget *actions = nullptr;
    void showActions(bool shown)
    {
        resting->setVisible(!shown);
        actions->setVisible(shown);
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        PopoverRow::enterEvent(event);
        showActions(true);
    }
    void leaveEvent(QEvent *event) override
    {
        PopoverRow::leaveEvent(event);
        showActions(hasFocus() || (focusWidget() && focusWidget()->hasFocus()));
    }
    void focusInEvent(QFocusEvent *event) override
    {
        PopoverRow::focusInEvent(event);
        showActions(true);
    }
    void focusOutEvent(QFocusEvent *event) override
    {
        PopoverRow::focusOutEvent(event);
        // Focus may be on its way to one of the actions.
        QTimer::singleShot(0, this, [this] { showActions(underMouse() || (focusWidget() && focusWidget()->hasFocus())); });
    }
};

// Enter and leaving the field keep the name; Escape doesn't.
class NameField : public QLineEdit
{
public:
    std::function<void(bool keep)> finished;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            return finish(false);
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            return finish(true);
        QLineEdit::keyPressEvent(event);
    }
    void focusOutEvent(QFocusEvent *event) override
    {
        QLineEdit::focusOutEvent(event);
        if (event->reason() != Qt::PopupFocusReason)
            finish(true);
    }

private:
    void finish(bool keep)
    {
        if (auto done = std::exchange(finished, {}))
            done(keep);
    }
};

} // namespace

ChatList::ChatList(ai::Workspace *workspace, QWidget *anchor)
    : Popover(anchor, 280), m_workspace(workspace), m_search(new SearchField(tr("Find a chat…"))),
      m_scroll(new QScrollArea), m_empty(new Text({}, &Palette::secondary, Typography::small))
{
    body()->addWidget(m_search);
    m_empty->setContentsMargins(8, 10, 8, 10);
    body()->addWidget(m_empty);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    body()->addWidget(m_scroll);
    m_search->setVisible(workspace->chats().size() >= kSearchFrom);
    connect(m_search, &SearchField::textChanged, this, [this] { setMode(Showing, {}); });
    connect(workspace, &QObject::destroyed, this, &QWidget::close);
    rebuild();
}

void ChatList::setMode(Mode mode, const QUuid &id)
{
    m_mode = mode;
    m_target = id;
    rebuild();
}

void ChatList::rebuild()
{
    if (!m_workspace)
        return;
    // The row that led here may still be handling its event.
    if (m_list) {
        m_scroll->takeWidget();
        m_list->hide();
        m_list->deleteLater();
    }
    m_list = new QWidget;
    auto *layout = new QVBoxLayout(m_list);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    const QString query = m_search->text().trimmed();
    int height = 0;
    for (const ai::Chat *chat : m_workspace->chatsByDate()) {
        const QString title = chat->title.isEmpty() ? tr("New chat") : chat->title;
        if (!query.isEmpty() && !title.contains(query, Qt::CaseInsensitive))
            continue;
        const bool isTarget = chat->id == m_target;
        QWidget *row = isTarget && m_mode == Renaming ? renameRow(chat->id, title)
            : isTarget && m_mode == Deleting          ? deleteRow(chat->id)
                                                      : chatRow(chat->id, title, relativeTime(chat->updatedAt));
        row->setFixedHeight(Metrics::fieldHeight);
        layout->addWidget(row);
        height += Metrics::fieldHeight + 2;
    }
    layout->addStretch(1);
    m_scroll->setWidget(m_list);
    m_list->setAutoFillBackground(false);
    m_empty->setText(query.isEmpty() ? tr("No chats yet.") : tr("No matching chats."));
    m_empty->setVisible(!height);
    m_scroll->setVisible(height);
    m_scroll->setFixedHeight(qBound(1, height - 2, kMaximumHeight));
    if (isVisible())
        fit();
    // Shown by the scroll area, so only now can it take the focus.
    for (auto *field : m_list->findChildren<QLineEdit *>()) {
        field->setFocus();
        field->selectAll();
    }
}

void ChatList::focusRow(const QUuid &id)
{
    if (auto *row = m_list->findChild<QWidget *>(id.toString()))
        row->setFocus();
}

QWidget *ChatList::chatRow(const QUuid &id, const QString &title, const QString &time)
{
    const bool isCurrent = id == m_workspace->currentChatId();
    auto *row = new ChatRow(title);
    row->setObjectName(id.toString());
    row->setCheckable(true);
    row->setChecked(isCurrent);
    auto *cells = new QHBoxLayout(row);
    cells->setContentsMargins(10, 0, 4, 0);
    cells->setSpacing(Spacing::control);
    auto *name = new ElidedLabel;
    name->setElideMode(Qt::ElideRight);
    name->setFullText(title);
    cells->addWidget(name, 1);
    if (isCurrent)
        row->resting = new IconView(QStringLiteral("check"), &Palette::accent);
    else
        row->resting = new Text(time, &Palette::secondary, Typography::caption);
    cells->addWidget(row->resting);
    row->resting->setContentsMargins(0, 0, 6, 0);
    row->actions = new QWidget;
    auto *actions = new QHBoxLayout(row->actions);
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(0);
    auto *rename = new IconButton(QStringLiteral("edit"), tr("Rename"), nullptr, Metrics::compactSize);
    auto *remove = new IconButton(QStringLiteral("trash"), tr("Delete chat"), nullptr, Metrics::compactSize);
    actions->addWidget(rename);
    actions->addWidget(remove);
    cells->addWidget(row->actions);
    row->actions->hide();
    connect(row, &QAbstractButton::clicked, this, [this, id] {
        const QPointer<ai::Workspace> workspace = m_workspace;
        close();
        if (workspace)
            workspace->switchChat(id);
    });
    connect(rename, &QAbstractButton::clicked, this, [this, id] { setMode(Renaming, id); });
    connect(remove, &QAbstractButton::clicked, this, [this, id] {
        // Nothing is lost with an empty chat.
        for (const ai::Chat &chat : m_workspace->chats())
            if (chat.id == id && chat.transcript.isEmpty())
                return this->remove(id);
        setMode(Deleting, id);
    });
    return row;
}

QWidget *ChatList::renameRow(const QUuid &id, const QString &title)
{
    auto *row = new QWidget;
    auto *cells = new QHBoxLayout(row);
    cells->setContentsMargins(10, 0, 10, 0);
    auto *field = new NameField;
    field->setObjectName(QStringLiteral("bareField"));
    field->setAccessibleName(tr("Chat name"));
    field->setText(title);
    field->finished = [this, id, field, title](bool keep) {
        const QString name = field->text().trimmed();
        QTimer::singleShot(0, this, [this, id, name, changed = keep && !name.isEmpty() && name != title] {
            if (changed && m_workspace)
                m_workspace->renameChat(id, name);
            if (m_mode == Renaming && m_target == id) {
                setMode(Showing, {});
                focusRow(id);
            }
        });
    };
    cells->addWidget(field);
    return row;
}

QWidget *ChatList::deleteRow(const QUuid &id)
{
    auto *row = new Surface(&Palette::removedSoft);
    auto *cells = new QHBoxLayout(row);
    cells->setContentsMargins(10, 0, 4, 0);
    cells->setSpacing(Spacing::detail);
    cells->addWidget(new Text(tr("Delete this chat?"), &Palette::ink, Typography::small), 1);
    auto *cancel = new ActionButton(tr("Cancel"));
    auto *erase = new ActionButton(tr("Delete"), ActionButton::Destructive);
    erase->setToolTip(tr("Messages are removed. Checkpoints are kept."));
    for (ActionButton *button : {cancel, erase}) {
        button->setCompact(true);
        cells->addWidget(button);
    }
    connect(cancel, &QAbstractButton::clicked, this, [this, id] {
        setMode(Showing, {});
        focusRow(id);
    });
    connect(erase, &QAbstractButton::clicked, this, [this, id] { remove(id); });
    QTimer::singleShot(0, cancel, [cancel] { cancel->setFocus(); });
    return row;
}

void ChatList::remove(const QUuid &id)
{
    m_workspace->deleteChat(id);
    setMode(Showing, {});
}

} // namespace Studio
