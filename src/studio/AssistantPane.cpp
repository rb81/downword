#include "AssistantPane.h"

#include "DocumentTab.h"
#include "StudioIcons.h"
#include "ai/AttachmentImport.h"
#include "studio/ModelPicker.h"

#include <QAccessible>
#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>

using namespace Studio;

namespace {

constexpr int kFollowDistance = 48;
constexpr int kDrawerHeight = 440;

// The name of the chat, which opens the list of them.
class ChatTitle : public QAbstractButton
{
public:
    static constexpr int kPadding = 8;

    ChatTitle()
    {
        setToolTip(AssistantPane::tr("Chats"));
        setCheckable(true);
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    }
    void setTitle(const QString &title)
    {
        if (text() == title)
            return;
        setText(title);
        setAccessibleName(AssistantPane::tr("Chat: %1").arg(title));
        updateGeometry();
    }
    QSize sizeHint() const override
    {
        const QFontMetrics metrics(Typography::ui(Typography::paneTitle, QFont::DemiBold));
        return {metrics.horizontalAdvance(text()) + 1 + 4 + 14 + 2 * kPadding, Metrics::actionSize};
    }
    QSize minimumSizeHint() const override { return {80, Metrics::actionSize}; }

protected:
    void nextCheckState() override {}
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || isChecked() || hasFocus()) {
            p.setPen(hasFocus() ? QPen(c.accent, 1.5) : QPen(Qt::NoPen));
            p.setBrush(c.hover);
            p.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), Metrics::controlRadius, Metrics::controlRadius);
        }
        p.setFont(Typography::ui(Typography::paneTitle, QFont::DemiBold));
        p.setPen(c.ink);
        const int room = width() - 2 * 8 - 14 - 4;
        const QString shown = p.fontMetrics().elidedText(text(), Qt::ElideRight, room);
        p.drawText(QRect(8, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
        paintIcon(p, QPointF(8 + p.fontMetrics().horizontalAdvance(shown) + 4, (height() - 14) / 2 + 1),
                  QStringLiteral("chevron"), c.secondary, 14);
    }
};

class DropHint : public QWidget
{
public:
    explicit DropHint(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), c.panel);
        p.setPen(QPen(c.accent, 1.5, Qt::DashLine));
        p.setBrush(c.accentSoft);
        p.drawRoundedRect(QRectF(rect()).adjusted(12, 12, -12, -12), Metrics::cardRadius, Metrics::cardRadius);
        const int middle = height() / 2;
        paintIcon(p, QPointF((width() - 28) / 2, middle - 32), QStringLiteral("file-upload"), c.accent, 28);
        p.setFont(Typography::ui(Typography::rowTitle, QFont::Medium));
        p.setPen(c.ink);
        p.drawText(QRect(0, middle + 4, width(), 24), Qt::AlignCenter, AssistantPane::tr("Drop to attach"));
    }
};

QStringList droppedFiles(const QMimeData *data)
{
    QStringList paths;
    for (const QUrl &url : data->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    return paths;
}

QScrollArea *plainScrollArea()
{
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    return scroll;
}

} // namespace

AssistantPane::AssistantPane(ai::Settings *settings, QWidget *parent)
    : StudioPane(tr("Writing assistant"), parent), m_settings(settings), m_titleBox(new QWidget),
      m_chatTitle(new ChatTitle), m_checkpoints(new IconButton(QStringLiteral("history"), tr("Checkpoints"))),
      m_newChat(new IconButton(QStringLiteral("message-plus"), tr("New chat"))), m_pages(new QStackedWidget)
{
    setAcceptDrops(true);
    auto *titleBox = new QHBoxLayout(m_titleBox);
    titleBox->setContentsMargins(0, 0, 0, 0);
    titleBox->addWidget(m_chatTitle);
    setHeaderWidget(m_titleBox, ChatTitle::kPadding); // the text, not its wash, lines up with the pane
    addHeaderAction(m_checkpoints);
    addHeaderAction(m_newChat);

    m_pages->addWidget(buildConsent());
    m_pages->addWidget(buildConversation());
    contentLayout()->addWidget(m_pages, 1);
    m_drop = new DropHint(this);

    connect(m_chatTitle, &QAbstractButton::clicked, this, &AssistantPane::showChats);
    connect(m_checkpoints, &QAbstractButton::clicked, this, [this] { showCheckpoints(); });
    connect(m_newChat, &QAbstractButton::clicked, this, [this] {
        if (!m_workspace)
            return;
        m_workspace->newChat();
        m_composer->clearText();
        m_composer->focusField();
    });
    m_highlightTimer.setSingleShot(true);
    m_highlightTimer.setInterval(300);
    connect(&m_highlightTimer, &QTimer::timeout, this, &AssistantPane::updateHighlightable);
    connect(m_settings, &ai::Settings::changed, this, &AssistantPane::refreshAround);
    refreshAround();
}

// -------------------------------------------------------------------- consent

QWidget *AssistantPane::buildConsent()
{
    QScrollArea *scroll = plainScrollArea();
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(Metrics::paneHeaderLeading, Spacing::section, Metrics::paneHeaderLeading, Spacing::section);
    layout->setSpacing(Spacing::section);
    const auto wrapped = [](const QString &text, Tint tint, qreal size, int weight = QFont::Normal) {
        auto *label = new Text(text, tint, size, weight);
        label->setWordWrap(true);
        return label;
    };
    auto *intro = new QVBoxLayout;
    intro->setSpacing(6);
    intro->addWidget(wrapped(tr("Before you start"), &Palette::ink, 14, QFont::DemiBold));
    intro->addWidget(wrapped(tr("The writing assistant works with the AI provider you choose in Settings. "
                                "Here’s how it handles your writing."), &Palette::secondary, Typography::body));
    layout->addLayout(intro);

    const auto point = [&](const QString &icon, const QString &title, const QString &text) {
        auto *row = new QHBoxLayout;
        row->setSpacing(Spacing::group);
        row->addWidget(new IconView(icon, &Palette::accent, Metrics::actionIcon), 0, Qt::AlignTop);
        auto *words = new QVBoxLayout;
        words->setSpacing(3);
        words->addWidget(wrapped(title, &Palette::ink, Typography::rowTitle, QFont::Medium));
        words->addWidget(wrapped(text, &Palette::secondary, Typography::body));
        row->addLayout(words, 1);
        layout->addLayout(row);
    };
    point(QStringLiteral("page"), tr("What’s shared"),
          tr("Your requests, any files you attach, and only the parts of the document a task needs."));
    point(QStringLiteral("database"), tr("What stays here"),
          tr("Chats and attachments are saved with this document on this computer."));
    point(QStringLiteral("shield-lock"), tr("Your provider, your choice"),
          tr("Each provider follows its own privacy terms. Local providers keep everything on this computer."));

    auto *more = new QVBoxLayout;
    more->setSpacing(Spacing::control);
    auto *toggle = new ActionButton(tr("Read more"), ActionButton::Link);
    auto *details = wrapped(tr("When you send a request, Downword shares what you wrote, any files or images you attach, "
                               "and the parts of the document the task needs with the provider you’ve selected. Cloud "
                               "providers process requests on their own servers, so it’s worth checking their privacy "
                               "policy before sharing anything sensitive. Text and image copies made from attachments "
                               "are kept with this document’s chats until you remove the last message that uses them."),
                            &Palette::secondary, Typography::small);
    details->hide();
    auto *toggleRow = new QHBoxLayout;
    toggleRow->addSpacing(-4); // the label lines up with the text
    toggleRow->addWidget(toggle);
    toggleRow->addStretch(1);
    more->addLayout(toggleRow);
    more->addWidget(details);
    layout->addLayout(more);
    connect(toggle, &QAbstractButton::clicked, details, [toggle, details] {
        details->setVisible(details->isHidden());
        toggle->setText(details->isHidden() ? tr("Read more") : tr("Show less"));
        toggle->updateGeometry();
    });

    auto *buttons = new QVBoxLayout;
    buttons->setSpacing(Spacing::control);
    m_continue = new ActionButton(tr("Continue"), ActionButton::Primary);
    auto *off = new ActionButton(tr("Turn Off AI"));
    off->setToolTip(tr("Turn off AI features. You can turn them back on in Settings."));
    for (QAbstractButton *button : {m_continue, static_cast<QAbstractButton *>(off)}) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttons->addWidget(button);
    }
    auto *note = wrapped(tr("You can change this at any time in Settings."), &Palette::secondary, Typography::caption);
    note->setAlignment(Qt::AlignHCenter);
    buttons->addWidget(note);
    layout->addLayout(buttons);
    layout->addStretch(1);
    connect(m_continue, &QAbstractButton::clicked, this, [this] {
        m_settings->setConsent(true);
        prepareModel();
        focusInput();
    });
    connect(off, &QAbstractButton::clicked, this, [this] { m_settings->setEnabled(false); });

    scroll->setWidget(content);
    content->setAutoFillBackground(false);
    return scroll;
}

// --------------------------------------------------------------- conversation

QWidget *AssistantPane::buildConversation()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_problem = new QWidget;
    auto *problemBox = new QVBoxLayout(m_problem);
    problemBox->setContentsMargins(Metrics::paneGutter, Spacing::group, Metrics::paneGutter, 0);
    auto *problem = new Surface(&Palette::removedSoft);
    auto *problemRow = new QHBoxLayout(problem);
    problemRow->setContentsMargins(12, 10, 6, 10);
    problemRow->setSpacing(Spacing::control);
    problemRow->addWidget(new IconView(QStringLiteral("alert-triangle"), &Palette::removed), 0, Qt::AlignTop);
    m_problemText = new SelectableText(&Palette::ink, Typography::small);
    problemRow->addWidget(m_problemText, 1, Qt::AlignTop);
    auto *dismiss = new IconButton(QStringLiteral("close"), tr("Dismiss"), nullptr, 20, 12);
    problemRow->addWidget(dismiss, 0, Qt::AlignTop);
    problemBox->addWidget(problem);
    m_problem->hide();
    layout->addWidget(m_problem);
    connect(dismiss, &QAbstractButton::clicked, this, [this] {
        if (m_workspace)
            m_workspace->dismissSystemError();
    });

    m_threadArea = new QWidget;
    m_threadArea->installEventFilter(this);
    auto *area = new QVBoxLayout(m_threadArea);
    area->setContentsMargins(0, 0, 0, 0);
    m_scroll = plainScrollArea();
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setFocusPolicy(Qt::NoFocus);
    auto *thread = new QWidget;
    m_thread = new QVBoxLayout(thread);
    m_thread->setContentsMargins(Metrics::paneGutter, 0, Metrics::paneGutter, Spacing::section);
    m_thread->setSpacing(0);
    m_thread->addStretch(1);
    m_scroll->setWidget(thread);
    thread->setAutoFillBackground(false);
    area->addWidget(m_scroll);
    layout->addWidget(m_threadArea, 1);
    QScrollBar *bar = m_scroll->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, [this, bar] {
        m_follows = bar->maximum() - bar->value() <= kFollowDistance;
        m_latest->setVisible(!m_follows);
    });
    connect(bar, &QScrollBar::rangeChanged, this, [this, bar] {
        if (m_follows)
            bar->setValue(bar->maximum());
        m_latest->setVisible(!m_follows && bar->maximum() - bar->value() > kFollowDistance);
    });

    m_welcome = new QWidget(m_threadArea);
    m_welcome->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *welcome = new QVBoxLayout(m_welcome);
    welcome->setContentsMargins(Metrics::paneGutter, 0, Metrics::paneGutter, 0);
    welcome->setSpacing(6);
    welcome->addStretch(1);
    welcome->addWidget(new IconView(QStringLiteral("feather"), &Palette::accent, 26), 0, Qt::AlignHCenter);
    welcome->addSpacing(6);
    auto *ask = new Text(tr("Ask about this document"), &Palette::ink, Typography::paneTitle, QFont::DemiBold);
    auto *edit = new Text(tr("Or describe an edit to make."), &Palette::secondary);
    for (Text *line : {ask, edit}) {
        line->setAlignment(Qt::AlignCenter);
        line->setWordWrap(true);
        welcome->addWidget(line);
    }
    welcome->addStretch(1);

    m_latest = new ActionButton(tr("Latest"), ActionButton::Secondary, QStringLiteral("arrow-down"));
    static_cast<ActionButton *>(m_latest)->setCompact(true);
    m_latest->setParent(m_threadArea);
    m_latest->setToolTip(tr("Go to the latest message"));
    m_latest->hide();
    connect(m_latest, &QAbstractButton::clicked, this, &AssistantPane::scrollToLatest);

    m_nudge = new QWidget;
    auto *nudgeBox = new QVBoxLayout(m_nudge);
    nudgeBox->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, 0);
    auto *nudge = new Surface(&Palette::accentSoft);
    nudge->setFixedHeight(34);
    auto *nudgeRow = new QHBoxLayout(nudge);
    nudgeRow->setContentsMargins(10, 0, 4, 0);
    nudgeRow->setSpacing(Spacing::control);
    nudgeRow->addWidget(new IconView(QStringLiteral("history"), &Palette::warning, kChatGlyph));
    auto *long_ = new ElidedLabel;
    long_->setFullText(tr("This chat is getting long"));
    nudgeRow->addWidget(long_, 1);
    auto *fresh = new ActionButton(tr("Start fresh"), ActionButton::Link);
    fresh->setCompact(true);
    nudgeRow->addWidget(fresh);
    nudgeBox->addWidget(nudge);
    m_nudge->hide();
    layout->addWidget(m_nudge);
    connect(fresh, &QAbstractButton::clicked, this, [this] {
        m_workspace->newChat();
        m_composer->focusField();
    });

    m_composer = new ChatComposer;
    layout->addWidget(m_composer);
    connect(m_composer, &ChatComposer::edited, this, [this] {
        m_welcome->setVisible(m_views.isEmpty() && !m_models && m_composer->isEmpty());
    });
    connect(m_composer, &ChatComposer::settingsRequested, this, &AssistantPane::settingsRequested);
    connect(m_composer, &ChatComposer::modelRequested, this, [this] { showModels(!m_models); });
    return page;
}

void AssistantPane::setWorkspace(ai::Workspace *workspace)
{
    if (workspace == m_workspace)
        return;
    if (m_workspace)
        m_workspace->disconnect(this);
    if (m_document)
        m_document->disconnect(this);
    showModels(false);
    if (m_chats)
        m_chats->close();
    // A message keeps a pointer to the workspace it came from.
    qDeleteAll(std::exchange(m_views, {}));
    m_workspace = workspace;
    m_document = workspace ? workspace->document() : nullptr;
    m_chatId = QUuid();
    m_canHighlight = false;
    m_highlightTimer.stop();
    m_composer->setWorkspace(workspace);
    if (!workspace)
        return;
    m_wasWorking = workspace->isWorking();
    connect(workspace, &ai::Workspace::changed, this, &AssistantPane::refresh);
    connect(workspace, &ai::Workspace::messageChanged, this, &AssistantPane::refreshMessage);
    connect(workspace, &ai::Workspace::workingChanged, this, &AssistantPane::workingChanged);
    if (m_document) {
        connect(m_document, &DocumentTab::changesHighlightChanged, this, &AssistantPane::refreshMessages);
        connect(m_document, &QTextEdit::textChanged, this, [this] {
            if (m_canHighlight && !m_workspace->isWorking())
                m_highlightTimer.start();
        });
    }
    refresh();
    prepareModel();
}

void AssistantPane::prepareModel()
{
    // Its context size shows below the field.
    if (m_workspace && isVisible() && m_settings->isEnabled() && m_settings->hasConsent())
        m_settings->ensureModelMetadata(m_workspace->effectiveConfiguration(), [] {});
}

void AssistantPane::refresh()
{
    if (!m_workspace)
        return;
    if (m_chatId != m_workspace->currentChatId()) {
        m_chatId = m_workspace->currentChatId();
        m_follows = true;
        showModels(false);
        if (m_workspace->messages().isEmpty())
            hideHighlight();
    }
    updateHighlightable();
    refreshMessages();
    refreshAround();
}

void AssistantPane::refreshAround()
{
    const bool ready = m_settings->hasConsent();
    m_pages->setCurrentIndex(ready ? 1 : 0);
    setTitleShown(!ready);
    m_titleBox->setVisible(ready);
    m_checkpoints->setVisible(ready);
    m_newChat->setVisible(ready);
    if (!m_workspace)
        return;
    const bool isEmpty = m_workspace->messages().isEmpty();
    static_cast<ChatTitle *>(m_chatTitle)->setTitle(isEmpty ? tr("New chat") : m_workspace->currentTitle());
    m_newChat->setEnabled(!isEmpty);
    m_problemText->setPlain(m_workspace->systemError());
    m_problem->setVisible(!m_workspace->systemError().isEmpty());
    m_composer->refresh();
    m_nudge->setVisible(!isEmpty && !m_workspace->isWorking() && m_composer->isNearContextLimit());
    m_welcome->setVisible(isEmpty && !m_models && m_composer->isEmpty());
}

void AssistantPane::refreshMessages()
{
    if (!m_workspace)
        return;
    const QList<ai::Message> messages = m_workspace->messages();
    QHash<QUuid, MessageView *> known;
    for (MessageView *view : std::as_const(m_views))
        known.insert(view->messageId(), view);
    QList<MessageView *> views;
    bool added = false;
    for (qsizetype i = 0; i < messages.size(); ++i) {
        const ai::Message &message = messages[i];
        MessageView *view = known.take(message.id);
        if (!view) {
            added = true;
            view = new MessageView(m_workspace);
            view->setContentsMargins(0, message.role == ai::Message::User ? 24 : 16, 0, 0);
            connect(view, &MessageView::retryRequested, this, [this] { m_workspace->retry(); });
            connect(view, &MessageView::continueRequested, this, [this](int rounds) { m_workspace->retry(rounds); });
            connect(view, &MessageView::reviewRequested, this, &AssistantPane::showCheckpoints);
            connect(view, &MessageView::highlightRequested, this, &AssistantPane::toggleHighlight);
            connect(view, &MessageView::revertRequested, this, &AssistantPane::revert);
            connect(view, &MessageView::removeAttachmentRequested, this,
                    [this, id = message.id](const QUuid &attachment) { m_workspace->removeAttachment(id, attachment); });
        }
        view->setMessage(message, optionsFor(message));
        views.append(view);
        if (m_thread->indexOf(view) != i)
            m_thread->insertWidget(int(i), view);
    }
    for (MessageView *gone : std::as_const(known)) {
        gone->hide();
        gone->deleteLater();
    }
    m_views = views;
    if (added)
        scrollToLatest();
}

void AssistantPane::refreshMessage(const QUuid &id)
{
    if (!m_workspace)
        return;
    for (MessageView *view : std::as_const(m_views)) {
        if (view->messageId() != id)
            continue;
        const QList<ai::Message> messages = m_workspace->messages();
        for (const ai::Message &message : messages)
            if (message.id == id)
                view->setMessage(message, optionsFor(message));
        return;
    }
}

MessageOptions AssistantPane::optionsFor(const ai::Message &message) const
{
    MessageOptions options;
    const bool idle = !m_workspace->isWorking();
    options.canRemoveAttachments = idle;
    const QList<ai::Message> messages = m_workspace->messages();
    if (idle && !messages.isEmpty() && messages.last().id == message.id) {
        options.canContinue = m_workspace->canContinueAfterRoundLimit();
        options.canRetry = !options.canContinue && m_workspace->canRetry();
    }
    if (!message.change || message.change->checkpointId.isNull())
        return options;
    const ai::Checkpoint *checkpoint = m_workspace->checkpoint(message.change->checkpointId);
    const bool isLatest = checkpoint && checkpoint->id == m_workspace->checkpoints().last().id;
    options.canReview = checkpoint;
    options.canHighlight = isLatest && m_canHighlight;
    options.isHighlighted = options.canHighlight && m_document && m_document->showsChanges();
    options.canRevert = isLatest && idle && checkpoint->available;
    return options;
}

void AssistantPane::workingChanged()
{
    const bool working = m_workspace->isWorking();
    if (working) {
        showModels(false);
        if (m_chats)
            m_chats->close();
    }
    refresh();
    if (std::exchange(m_wasWorking, working) && !working && !m_workspace->messages().isEmpty()) {
        const ai::Message last = m_workspace->messages().last();
        if (last.role != ai::Message::Assistant || last.isRestoration())
            return;
        if (last.status == ai::Message::Failed)
            announce(tr("Assistant failed: %1").arg(last.failure), true);
        else if (last.status == ai::Message::Complete && last.change)
            announce(tr("Assistant finished. %1 lines added, %2 lines removed.")
                         .arg(last.change->insertions).arg(last.change->deletions));
        else if (last.status == ai::Message::Complete)
            announce(tr("Assistant finished replying."));
    }
}

void AssistantPane::announce(const QString &text, bool isUrgent)
{
    QAccessibleAnnouncementEvent event(this, text);
    event.setPoliteness(isUrgent ? QAccessible::AnnouncementPoliteness::Assertive
                                 : QAccessible::AnnouncementPoliteness::Polite);
    QAccessible::updateAccessibility(&event);
}

// ------------------------------------------------------------- shown changes

const ai::Checkpoint *AssistantPane::shownCheckpoint() const
{
    if (!m_workspace || !m_document || m_workspace->isWorking() || m_workspace->checkpoints().isEmpty())
        return nullptr;
    const ai::Checkpoint &latest = m_workspace->checkpoints().last();
    return latest.available && latest.after == m_document->markdown() ? &latest : nullptr;
}

void AssistantPane::updateHighlightable()
{
    const bool can = shownCheckpoint();
    if (std::exchange(m_canHighlight, can) != can)
        refreshMessages();
}

void AssistantPane::toggleHighlight()
{
    if (!m_document)
        return;
    if (m_document->showsChanges())
        m_document->hideChanges();
    else if (const ai::Checkpoint *checkpoint = shownCheckpoint())
        m_document->showChangesSince(checkpoint->before);
}

void AssistantPane::hideHighlight()
{
    if (m_document && m_document->showsChanges())
        m_document->hideChanges();
}

void AssistantPane::revert(const QUuid &checkpointId)
{
    const QList<ai::Checkpoint> &all = m_workspace->checkpoints();
    if (all.isEmpty() || all.last().id != checkpointId)
        return;
    m_workspace->restore(all.size() > 1 ? all[all.size() - 2].id : QUuid());
}

// ------------------------------------------------------------------- windows

void AssistantPane::showCheckpoints(const QUuid &checkpointId)
{
    if (!m_workspace)
        return;
    auto *dialog = new CheckpointsDialog(m_workspace, checkpointId, window());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void AssistantPane::showChats()
{
    if (!m_workspace)
        return;
    m_chats = new ChatList(m_workspace, m_chatTitle);
    m_chatTitle->setChecked(true);
    connect(m_chats, &QObject::destroyed, m_chatTitle, [title = m_chatTitle] { title->setChecked(false); });
    m_chats->openBelow();
}

void AssistantPane::showModels(bool shown)
{
    if (shown == bool(m_models))
        return;
    if (!shown) {
        ModelPicker *picker = m_models;
        const bool hadFocus = picker->isAncestorOf(focusWidget());
        m_models.clear();
        picker->hide();
        picker->deleteLater();
        refreshAround();
        if (hadFocus)
            m_composer->focusField();
        return;
    }
    if (!m_workspace || m_workspace->isWorking())
        return;
    const ai::Configuration configuration = m_workspace->effectiveConfiguration();
    m_models = new ModelPicker(m_settings, ModelPicker::InChat, configuration.id, configuration.resolvedModel(), m_threadArea);
    connect(m_models, &ModelPicker::closeRequested, this, [this] { showModels(false); });
    connect(m_models, &ModelPicker::settingsRequested, this, [this] {
        showModels(false);
        emit settingsRequested();
    });
    connect(m_models, &ModelPicker::providerChosen, this, [this](const QString &id, const QString &model) {
        m_workspace->selectConfiguration(id, model);
        prepareModel();
    });
    connect(m_models, &ModelPicker::chosen, this, [this](const QString &id, const QString &model) {
        m_workspace->selectConfiguration(id, model);
        prepareModel();
        showModels(false);
    });
    m_welcome->hide();
    placeOverlays();
    m_models->show();
    m_models->raise();
    m_models->setFocus();
}

void AssistantPane::placeOverlays()
{
    const QRect area = m_threadArea->rect();
    m_welcome->setGeometry(area);
    const QSize latest = m_latest->sizeHint();
    m_latest->setGeometry(QRect(QPoint((area.width() - latest.width()) / 2, area.height() - latest.height() - 8), latest));
    if (m_models) {
        const int height = qMin(kDrawerHeight, area.height());
        m_models->setGeometry(0, area.height() - height, area.width(), height);
    }
}

void AssistantPane::scrollToLatest()
{
    m_follows = true;
    m_latest->hide();
    m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
}

void AssistantPane::focusInput()
{
    if (m_settings->hasConsent())
        m_composer->focusField();
    else
        m_continue->setFocus();
}

void AssistantPane::send(const QString &instruction)
{
    if (m_settings->hasConsent())
        m_composer->sendText(instruction);
}

// -------------------------------------------------------------------- events

bool AssistantPane::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_threadArea && event->type() == QEvent::Resize)
        placeOverlays();
    return StudioPane::eventFilter(watched, event);
}

void AssistantPane::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_models)
        return showModels(false);
    StudioPane::keyPressEvent(event);
}

void AssistantPane::showEvent(QShowEvent *event)
{
    StudioPane::showEvent(event);
    if (!event->spontaneous())
        prepareModel();
}

void AssistantPane::hideEvent(QHideEvent *event)
{
    StudioPane::hideEvent(event);
    if (event->spontaneous())
        return;
    hideHighlight();
    showModels(false);
}

void AssistantPane::dragEnterEvent(QDragEnterEvent *event)
{
    if (!m_workspace || !m_settings->hasConsent() || m_workspace->isWorking() || droppedFiles(event->mimeData()).isEmpty())
        return;
    event->setDropAction(Qt::CopyAction);
    event->accept();
    m_drop->setGeometry(rect());
    m_drop->raise();
    m_drop->show();
}

void AssistantPane::dragLeaveEvent(QDragLeaveEvent *) { m_drop->hide(); }

void AssistantPane::dropEvent(QDropEvent *event)
{
    m_drop->hide();
    event->setDropAction(Qt::CopyAction);
    event->accept();
    QStringList paths = droppedFiles(event->mimeData());
    const bool refused = paths.removeIf([](const QString &path) { return !ai::AttachmentImport::accepts(path); });
    m_composer->addFiles(paths);
    if (refused)
        m_composer->showError(tr("Only text, Markdown, PDF, Word and image files can be attached."));
    m_composer->focusField();
}
