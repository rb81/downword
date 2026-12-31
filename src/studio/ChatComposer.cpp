#include "ChatComposer.h"

#include "DocumentTab.h"
#include "StudioIcons.h"
#include "StudioPaneComponents.h"
#include "ai/AttachmentImport.h"
#include "ai/Workspace.h"

#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScrollArea>
#include <QThreadPool>

#include <cmath>

namespace Studio {

namespace {

constexpr int kVisibleLines = 8;
constexpr int kChipHeight = 26;

// Files that tell AI agents how to work.
bool isInstructionFile(const QString &path)
{
    static const QStringList names{QStringLiteral("agents.md"), QStringLiteral("claude.md"),
                                   QStringLiteral("gemini.md"), QStringLiteral("copilot-instructions.md"),
                                   QStringLiteral("skill.md")};
    return names.contains(QFileInfo(path).fileName().toLower());
}

class SendButton : public QAbstractButton
{
public:
    explicit SendButton(QWidget *parent = nullptr) : QAbstractButton(parent)
    {
        setFixedSize(Metrics::compactSize, Metrics::compactSize);
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
    }
    void setStops(bool stops)
    {
        m_stops = stops;
        setToolTip(stops ? ChatComposer::tr("Stop") : ChatComposer::tr("Send"));
        setAccessibleName(toolTip());
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(!isEnabled() ? c.fill : underMouse() ? c.accentHover : c.accent);
        p.drawRoundedRect(rect(), Metrics::rowRadius, Metrics::rowRadius);
        paintIcon(p, QPointF((width() - 16) / 2, (height() - 16) / 2),
                  m_stops ? QStringLiteral("player-stop") : QStringLiteral("arrow-up"),
                  isEnabled() ? c.onAccent : c.tertiary, 16);
        if (hasFocus()) {
            p.setPen(QPen(c.ink, 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), Metrics::rowRadius, Metrics::rowRadius);
        }
    }

private:
    bool m_stops = false;
};

void paintPill(QPainter &p, const QAbstractButton *button, const Palette &c)
{
    p.setRenderHint(QPainter::Antialiasing);
    const bool hover = button->underMouse() && button->isEnabled();
    p.setPen(QPen(button->hasFocus() ? c.accent : c.line, 1));
    p.setBrush(hover || button->isChecked() ? c.hover : Qt::transparent);
    const QRectF box = QRectF(button->rect()).adjusted(.5, .5, -.5, -.5);
    p.drawRoundedRect(box, box.height() / 2, box.height() / 2);
}

QString attachmentDetail(const ai::Attachment &attachment)
{
    if (attachment.isImage())
        return ChatComposer::tr("%1×%2 · %3").arg(attachment.width).arg(attachment.height)
            .arg(formattedBytes(attachment.sourceByteCount));
    return ChatComposer::tr("%1 · about %2 tokens")
        .arg(attachment.formatName(), QLocale().toString(attachment.estimatedTokens()));
}

} // namespace

// --------------------------------------------------------------------- field

MessageField::MessageField(QWidget *parent) : QTextEdit(parent)
{
    setAcceptRichText(false);
    setFrameShape(QFrame::NoFrame);
    setTabChangesFocus(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    setPlaceholderText(tr("Ask anything…"));
    setAccessibleName(tr("Message"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(this, &QTextEdit::textChanged, this, &MessageField::fitHeight);
    QEvent style(QEvent::StyleChange);
    changeEvent(&style);
}

void MessageField::changeEvent(QEvent *event)
{
    QTextEdit::changeEvent(event);
    if (event->type() != QEvent::StyleChange)
        return;
    const Palette c = currentPalette();
    QPalette colors = palette();
    if (colors.color(QPalette::Text) == c.ink && colors.color(QPalette::PlaceholderText) == c.tertiary)
        return;
    colors.setColor(QPalette::Text, c.ink);
    colors.setColor(QPalette::PlaceholderText, c.tertiary);
    colors.setColor(QPalette::Highlight, c.textSelection);
    colors.setColor(QPalette::HighlightedText, c.ink);
    colors.setColor(QPalette::Base, Qt::transparent);
    setPalette(colors);
    setFont(Typography::ui(Typography::rowTitle));
    fitHeight();
}

void MessageField::resizeEvent(QResizeEvent *event)
{
    QTextEdit::resizeEvent(event);
    fitHeight();
}

void MessageField::fitHeight()
{
    const int line = QFontMetrics(font()).lineSpacing();
    const int wanted = int(std::ceil(document()->size().height()));
    const int height = qBound(line, wanted, line * kVisibleLines);
    setVerticalScrollBarPolicy(wanted > height ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    if (height != minimumHeight())
        setFixedHeight(height);
}

void MessageField::keyPressEvent(QKeyEvent *event)
{
    const bool isReturn = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (isReturn && !(event->modifiers() & Qt::ShiftModifier)) {
        emit sendRequested();
        event->accept();
        return;
    }
    QTextEdit::keyPressEvent(event);
}

void MessageField::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->ignore();
    else
        QTextEdit::dragEnterEvent(event);
}

bool MessageField::canInsertFromMimeData(const QMimeData *source) const
{
    return source->hasUrls() || QTextEdit::canInsertFromMimeData(source);
}

void MessageField::insertFromMimeData(const QMimeData *source)
{
    QStringList paths;
    for (const QUrl &url : source->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    if (!paths.isEmpty())
        emit filesPasted(paths);
    else
        QTextEdit::insertFromMimeData(source);
}

// --------------------------------------------------------------------- pills

ModelPill::ModelPill(QWidget *parent) : QAbstractButton(parent)
{
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
}

void ModelPill::setModel(const ai::Configuration &configuration, const QString &name, bool configured)
{
    m_provider = ai::providerInfo(configuration.provider).id;
    m_configured = configured;
    setText(name.isEmpty() ? tr("Choose a model") : name);
    setAccessibleName(tr("Model: %1").arg(text()));
    setToolTip(configured ? tr("%1 · %2").arg(configuration.name, configuration.resolvedModel()).toHtmlEscaped()
                          : tr("This provider isn’t set up yet"));
    updateGeometry();
    update();
}

QSize ModelPill::sizeHint() const
{
    const QFontMetrics metrics(Typography::ui(Typography::small, QFont::Medium));
    return {metrics.horizontalAdvance(text()) + 1 + 8 + kChatGlyph + 6 + 4 + 12 + 8 + (m_configured ? 0 : 12), kChipHeight};
}

void ModelPill::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    paintPill(p, this, c);
    p.setOpacity(isEnabled() ? 1 : .55);
    paintProviderIcon(p, QPointF(8, (height() - kChatGlyph) / 2), m_provider, kChatGlyph);
    int left = 8 + kChatGlyph + 6;
    if (!m_configured) {
        p.setPen(Qt::NoPen);
        p.setBrush(c.warning);
        p.drawEllipse(QRectF(left, (height() - 6) / 2.0, 6, 6));
        left += 12;
    }
    p.setFont(Typography::ui(Typography::small, QFont::Medium));
    p.setPen(c.ink);
    const int room = width() - left - 4 - 12 - 8;
    p.drawText(QRect(left, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft,
               p.fontMetrics().elidedText(text(), Qt::ElideMiddle, room));
    paintIcon(p, QPointF(width() - 20, (height() - 12) / 2),
              isChecked() ? QStringLiteral("chevron") : QStringLiteral("chevron-up"), c.secondary, 12);
}

ContextButton::ContextButton(QWidget *parent) : QAbstractButton(parent)
{
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void ContextButton::setReading(const ContextReading &reading)
{
    m_reading = reading;
    setToolTip(reading.tooltip());
    setAccessibleName(tr("Context"));
    setAccessibleDescription(reading.tooltip());
    updateGeometry();
    update();
}

QSize ContextButton::sizeHint() const
{
    const QString label = m_reading ? m_reading->label() : QString();
    const int text = QFontMetrics(Typography::ui(Typography::small, QFont::Medium)).horizontalAdvance(label);
    return {8 + (label.isEmpty() ? 0 : text + 6) + kChatGlyph + 8, kChipHeight};
}

void ContextButton::paintEvent(QPaintEvent *)
{
    if (!m_reading)
        return;
    const Palette c = currentPalette();
    QPainter p(this);
    paintPill(p, this, c);
    p.setFont(Typography::ui(Typography::small, QFont::Medium));
    p.setPen(m_reading->isNearLimit() ? c.*m_reading->tint() : c.secondary);
    p.drawText(rect().adjusted(8, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, m_reading->label());
    drawContextRing(p, QRectF(width() - 8 - kChatGlyph, (height() - kChatGlyph) / 2.0, kChatGlyph, kChatGlyph), 2, *m_reading);
}

// ------------------------------------------------------------------ composer

ChatComposer::ChatComposer(QWidget *parent)
    : QWidget(parent), m_surface(new Surface(&Palette::page, &Palette::lineStrong)), m_tray(new QWidget),
      m_chips(new FlowLayout(0, 6, 6)), m_error(new QWidget),
      m_errorText(new Text({}, &Palette::removed, Typography::small)), m_field(new MessageField),
      m_attach(new IconButton(QStringLiteral("paperclip"), tr("Attach files"), nullptr, Metrics::compactSize)),
      m_suggest(new IconButton(QStringLiteral("checklist"), tr("Suggestions for this file"), nullptr, Metrics::compactSize)),
      m_send(new SendButton), m_model(new ModelPill), m_context(new ContextButton)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, Spacing::group);
    layout->setSpacing(Spacing::control);

    auto *inside = new QVBoxLayout(m_surface);
    inside->setContentsMargins(12, 10, 8, 8);
    inside->setSpacing(Spacing::control);

    auto *tray = new QVBoxLayout(m_tray);
    tray->setContentsMargins(0, 0, 4, 0);
    tray->setSpacing(6);
    tray->addLayout(m_chips);
    auto *errorRow = new QHBoxLayout(m_error);
    errorRow->setContentsMargins(0, 0, 0, 0);
    errorRow->setSpacing(6);
    m_errorText->setTextFormat(Qt::PlainText);
    m_errorText->setWordWrap(true);
    m_errorText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    errorRow->addWidget(m_errorText, 1);
    auto *dismiss = new IconButton(QStringLiteral("close"), tr("Dismiss"), nullptr, 20, 12);
    errorRow->addWidget(dismiss, 0, Qt::AlignTop);
    tray->addWidget(m_error);
    inside->addWidget(m_tray);
    inside->addWidget(m_field);

    auto *actions = new QHBoxLayout;
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(Spacing::detail);
    actions->addSpacing(-6); // the paperclip lines up with the text
    actions->addWidget(m_attach);
    actions->addWidget(m_suggest);
    actions->addStretch(1);
    actions->addWidget(m_send);
    inside->addLayout(actions);
    layout->addWidget(m_surface);

    auto *below = new QHBoxLayout;
    below->setContentsMargins(0, 0, 0, 0);
    below->setSpacing(Spacing::control);
    below->addWidget(m_model);
    below->addStretch(1);
    below->addWidget(m_context);
    layout->addLayout(below);

    setTabOrder(m_field, m_attach);
    setTabOrder(m_attach, m_suggest);
    setTabOrder(m_suggest, m_send);
    setTabOrder(m_send, m_model);
    setTabOrder(m_model, m_context);

    connect(dismiss, &QAbstractButton::clicked, this, [this] { showError({}); });
    connect(m_field, &QTextEdit::textChanged, this, [this] {
        if (m_loading || !m_workspace)
            return;
        draft().text = m_field->toPlainText();
        updateSend();
        emit edited();
    });
    connect(m_field, &MessageField::sendRequested, this, &ChatComposer::send);
    connect(m_field, &MessageField::filesPasted, this, &ChatComposer::addFiles);
    connect(m_send, &QAbstractButton::clicked, this, [this] {
        if (m_workspace && m_workspace->isWorking())
            m_workspace->stop();
        else
            send();
    });
    connect(m_attach, &QAbstractButton::clicked, this, &ChatComposer::showAttachments);
    connect(m_suggest, &QAbstractButton::clicked, this, &ChatComposer::showSuggestions);
    connect(m_model, &QAbstractButton::clicked, this, &ChatComposer::modelRequested);
    connect(m_context, &QAbstractButton::clicked, this, &ChatComposer::showContext);
}

void ChatComposer::setWorkspace(ai::Workspace *workspace)
{
    if (workspace == m_workspace)
        return;
    closePopovers();
    m_workspace = workspace;
    if (!workspace)
        return;
    if (!m_drafts.contains(workspace)) {
        m_drafts[workspace].chatId = workspace->currentChatId();
        connect(workspace, &QObject::destroyed, this, [this, workspace] { m_drafts.remove(workspace); });
    }
    m_loading = true;
    m_field->setPlainText(draft().text);
    m_field->moveCursor(QTextCursor::End);
    m_loading = false;
    rebuildTray();
    refresh();
}

void ChatComposer::refresh()
{
    if (!m_workspace)
        return;
    Draft &current = draft();
    if (current.chatId != m_workspace->currentChatId()) {
        // The first message creates its chat; that isn't a switch.
        const bool switched = !current.chatId.isNull();
        current.chatId = m_workspace->currentChatId();
        if (switched) {
            current.reused.clear();
            current.added.clear();
            current.importing = 0;
            ++current.revision;
            current.error.clear();
            closePopovers();
            rebuildTray();
        }
    }
    const ai::Settings *settings = m_workspace->settings();
    const ai::Configuration configuration = m_workspace->effectiveConfiguration();
    m_model->setModel(configuration, settings->modelDisplayName(configuration), settings->isConfigured(configuration.id));
    m_context->setReading(ContextReading(*settings, configuration, m_workspace->usage()));
    m_suggest->setVisible(m_workspace->document() && isInstructionFile(m_workspace->document()->filePath()));
    updateSend();
}

void ChatComposer::updateSend()
{
    const bool working = m_workspace && m_workspace->isWorking();
    static_cast<SendButton *>(m_send)->setStops(working);
    m_send->setEnabled(working || (m_workspace && !draft().importing && !draft().text.trimmed().isEmpty()));
    m_attach->setEnabled(m_workspace && !working && !draft().importing);
    m_suggest->setEnabled(!working);
    m_model->setEnabled(!working);
}

void ChatComposer::focusField() { m_field->setFocus(Qt::OtherFocusReason); }

bool ChatComposer::isEmpty() const
{
    const Draft current = m_drafts.value(m_workspace);
    return current.text.isEmpty() && !current.files() && !current.importing && current.error.isEmpty();
}

bool ChatComposer::isNearContextLimit() const { return m_context->reading() && m_context->reading()->isNearLimit(); }

void ChatComposer::clearText() { m_field->clear(); }

void ChatComposer::closePopovers()
{
    if (m_popover)
        m_popover->close();
}

void ChatComposer::showError(const QString &error)
{
    if (!m_workspace)
        return;
    draft().error = error;
    rebuildTray();
}

void ChatComposer::appendText(const QString &text)
{
    const QString before = m_field->toPlainText().trimmed();
    m_field->setPlainText(before.isEmpty() ? text : before + QStringLiteral("\n\n") + text);
    m_field->moveCursor(QTextCursor::End);
    focusField();
}

void ChatComposer::send()
{
    if (!m_workspace || !m_send->isEnabled() || m_workspace->isWorking())
        return;
    ai::Workspace *workspace = m_workspace;
    const Draft sending = draft();
    workspace->send(sending.text, sending.reused, sending.added,
                    [self = QPointer(this), workspace, sending](bool sent, const QString &error) {
                        if (!self || !self->m_drafts.contains(workspace))
                            return;
                        Draft &now = self->m_drafts[workspace];
                        now.error = error;
                        if (sent) {
                            // Anything written meanwhile belongs to the next message.
                            if (now.text == sending.text)
                                now.text.clear();
                            now.reused.removeIf([&](const QUuid &id) { return sending.reused.contains(id); });
                            now.added.removeIf([&](const ai::Attachment &added) {
                                return std::ranges::any_of(sending.added, [&](const auto &a) { return a.id == added.id; });
                            });
                        }
                        if (workspace != self->m_workspace)
                            return;
                        if (self->m_field->toPlainText() != now.text)
                            self->m_field->setPlainText(now.text);
                        self->rebuildTray();
                    });
}

void ChatComposer::sendText(const QString &text)
{
    if (!m_workspace)
        return;
    m_workspace->send(text, {}, {}, [self = QPointer(this), workspace = m_workspace](bool, const QString &error) {
        if (self && workspace && workspace == self->m_workspace && !error.isEmpty())
            self->showError(error);
    });
}

void ChatComposer::rebuildTray()
{
    while (QLayoutItem *item = m_chips->takeAt(0)) {
        if (QWidget *chip = item->widget()) {
            chip->hide();
            chip->deleteLater(); // it may be the one that was clicked
        }
        delete item;
    }
    if (!m_workspace)
        return;
    const Draft &current = draft();
    const auto add = [&](const ai::Attachment &attachment, const QByteArray &image) {
        auto *chip = new AttachmentChip(attachment, image, tr("Remove from this message"));
        connect(chip, &AttachmentChip::removed, this, [this, id = attachment.id] {
            draft().reused.removeAll(id);
            draft().added.removeIf([&](const ai::Attachment &a) { return a.id == id; });
            rebuildTray();
            focusField();
        });
        m_chips->addWidget(chip);
    };
    for (const ai::Attachment &attachment : m_workspace->attachments(current.reused))
        add(attachment, m_workspace->imageData(attachment));
    for (const ai::Attachment &attachment : current.added)
        add(attachment, attachment.imageData);
    if (current.importing) {
        auto *busy = new QWidget;
        auto *cells = new QHBoxLayout(busy);
        cells->setContentsMargins(0, 6, 0, 6);
        cells->setSpacing(6);
        cells->addWidget(new Spinner(12));
        cells->addWidget(new Text(tr("Adding…"), &Palette::secondary, Typography::small));
        m_chips->addWidget(busy);
    }
    m_errorText->setText(current.error);
    m_error->setVisible(!current.error.isEmpty());
    m_tray->setVisible(m_chips->count() || !current.error.isEmpty());
    updateSend();
    emit edited();
}

// --------------------------------------------------------------------- files

void ChatComposer::chooseFiles()
{
    if (!m_workspace)
        return;
    QPointer<ai::Workspace> workspace = m_workspace;
    QFileDialog dialog(this, tr("Attach files"));
    dialog.setFileMode(QFileDialog::ExistingFiles);
    dialog.setNameFilter(ai::AttachmentImport::fileDialogFilter());
    showHiddenFilesIfWanted(dialog);
    if (dialog.exec() == QDialog::Accepted && workspace)
        addTo(workspace, dialog.selectedFiles());
    focusField();
}

void ChatComposer::addFiles(const QStringList &paths)
{
    if (m_workspace && !m_workspace->isWorking())
        addTo(m_workspace, paths);
}

void ChatComposer::addTo(ai::Workspace *workspace, const QStringList &paths)
{
    if (paths.isEmpty() || !m_drafts.contains(workspace))
        return;
    Draft &current = m_drafts[workspace];
    if (current.files() + current.importing + paths.size() > ai::AttachmentImport::kMaxPerMessage) {
        current.error = tr("Add no more than %1 files to one message.").arg(ai::AttachmentImport::kMaxPerMessage);
        if (workspace == m_workspace)
            rebuildTray();
        return;
    }
    current.error.clear();
    current.importing += int(paths.size());
    if (workspace == m_workspace)
        rebuildTray();
    QThreadPool::globalInstance()->start([self = QPointer(this), workspace, paths, revision = current.revision] {
        QList<ai::AttachmentImport> results;
        for (const QString &path : paths)
            results.append(ai::AttachmentImport::read(path));
        // The application outlives its thread pool's work; the composer may not.
        QMetaObject::invokeMethod(qApp, [self, workspace, results, revision] {
            if (!self || !self->m_drafts.contains(workspace))
                return;
            Draft &now = self->m_drafts[workspace];
            if (now.revision != revision)
                return;
            now.importing -= int(results.size());
            QStringList errors;
            for (const ai::AttachmentImport &result : results) {
                if (result.attachment)
                    now.added.append(*result.attachment);
                else
                    errors.append(result.error);
            }
            now.error = errors.join(u'\n');
            if (workspace == self->m_workspace)
                self->rebuildTray();
        });
    });
}

void ChatComposer::showAttachments()
{
    if (!m_workspace)
        return;
    const QList<ai::Attachment> reusable = m_workspace->reusableAttachments();
    if (reusable.isEmpty())
        return chooseFiles();

    m_popover = new Popover(m_attach, 284);
    auto *choose = new PopoverRow(tr("Choose files…"));
    auto *chooseCells = new QHBoxLayout(choose);
    chooseCells->setContentsMargins(8, 0, 8, 0);
    chooseCells->setSpacing(10);
    chooseCells->addWidget(new IconView(QStringLiteral("file-plus"), &Palette::secondary));
    chooseCells->addWidget(new Text(tr("Choose files…")), 1);
    connect(choose, &QAbstractButton::clicked, this, [this] {
        closePopovers();
        chooseFiles();
    }, Qt::QueuedConnection);
    m_popover->body()->addWidget(choose);
    m_popover->body()->addWidget(new Hairline);
    auto *heading = new Text(tr("Used in this document"), &Palette::secondary, Typography::caption, QFont::Medium);
    heading->setContentsMargins(8, 8, 8, 2);
    m_popover->body()->addWidget(heading);

    auto *rows = new QWidget;
    auto *list = new QVBoxLayout(rows);
    list->setContentsMargins(0, 0, 0, 0);
    list->setSpacing(2);
    auto *note = new Text({}, &Palette::tertiary, Typography::caption);
    note->setWordWrap(true);
    note->setContentsMargins(8, 6, 8, 4);
    const auto describe = [this, note] {
        note->setText(tr("%1 of %2 files · Drop files on the assistant to attach")
                          .arg(draft().files()).arg(ai::AttachmentImport::kMaxPerMessage));
    };
    describe();
    for (const ai::Attachment &attachment : reusable) {
        auto *row = new PopoverRow(attachment.filename);
        row->setCheckable(true);
        row->setChecked(draft().reused.contains(attachment.id));
        row->setFixedHeight(44);
        auto *cells = new QHBoxLayout(row);
        cells->setContentsMargins(8, 4, 8, 4);
        cells->setSpacing(10);
        cells->addWidget(new AttachmentThumbnail(attachment, attachment.isImage() ? m_workspace->imageData(attachment)
                                                                                  : QByteArray(), 28));
        auto *text = new QVBoxLayout;
        text->setSpacing(0);
        text->addStretch(1);
        auto *name = new ElidedLabel;
        name->setFullText(attachment.filename);
        text->addWidget(name);
        text->addWidget(new Text(attachmentDetail(attachment), &Palette::secondary, Typography::caption));
        text->addStretch(1);
        cells->addLayout(text, 1);
        auto *mark = new IconButton(QStringLiteral("circle-plus"), {}, nullptr, 20);
        mark->setAttribute(Qt::WA_TransparentForMouseEvents);
        mark->setFocusPolicy(Qt::NoFocus);
        cells->addWidget(mark);
        const auto showState = [row, mark] {
            mark->setIconName(row->isChecked() ? QStringLiteral("circle-check") : QStringLiteral("circle-plus"), {});
            mark->setTint(row->isChecked() ? &Palette::accent : &Palette::secondary);
        };
        showState();
        connect(row, &QAbstractButton::toggled, this, [=, this, id = attachment.id](bool on) {
            Draft &current = draft();
            if (on == current.reused.contains(id))
                return;
            if (!on) {
                current.reused.removeAll(id);
            } else if (current.files() >= ai::AttachmentImport::kMaxPerMessage) {
                current.error = tr("Add no more than %1 files to one message.").arg(ai::AttachmentImport::kMaxPerMessage);
                row->setChecked(false);
            } else {
                current.reused.append(id);
                current.error.clear();
            }
            showState();
            describe();
            rebuildTray();
        });
        list->addWidget(row);
    }
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidget(rows);
    rows->setAutoFillBackground(false); // setWidget turns it on
    scroll->setFixedHeight(qMin(280, int(reusable.size()) * 46 - 2));
    m_popover->body()->addWidget(scroll);
    m_popover->body()->addWidget(note);
    m_popover->openAbove();
    choose->setFocus();
}

// ------------------------------------------------------------ other popovers

void ChatComposer::showContext()
{
    if (!m_context->reading())
        return;
    const ContextReading reading = *m_context->reading();
    m_popover = new Popover(m_context, 272);
    QVBoxLayout *body = m_popover->body();
    body->setContentsMargins(16, 16, 16, 16);
    body->setSpacing(Spacing::group);

    class Ring : public QWidget
    {
    public:
        explicit Ring(const ContextReading &r) : m_reading(r) { setFixedSize(48, 48); }

    protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter p(this);
            drawContextRing(p, rect(), 5, m_reading);
            p.setFont(Typography::ui(Typography::caption, QFont::DemiBold));
            p.setPen(currentPalette().ink);
            p.drawText(rect(), Qt::AlignCenter, m_reading.label());
        }

    private:
        ContextReading m_reading;
    };
    auto *head = new QHBoxLayout;
    head->setSpacing(Spacing::group);
    head->addWidget(new Ring(reading));
    auto *titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addStretch(1);
    titles->addWidget(new Text(tr("Context"), &Palette::ink, Typography::rowTitle, QFont::DemiBold));
    auto *used = new Text(reading.usedLine(), &Palette::secondary, Typography::small);
    used->setWordWrap(true);
    titles->addWidget(used);
    titles->addStretch(1);
    head->addLayout(titles, 1);
    body->addLayout(head);
    body->addWidget(new Hairline);

    const auto row = [&](const QString &name, int tokens) {
        auto *line = new QHBoxLayout;
        line->addWidget(new Text(name, &Palette::secondary, Typography::small), 1);
        line->addWidget(new Text(QLocale().toString(tokens), &Palette::ink, Typography::small, QFont::Medium));
        body->addLayout(line);
    };
    row(tr("Window"), reading.resolution.tokens);
    row(tr("Available for input"), reading.available);
    row(tr("Reserved for reply"), reading.reserved);
    if (reading.usage && reading.usage->completionTokens >= 0)
        row(tr("Last reply"), reading.usage->completionTokens);
    body->addWidget(new Hairline);
    auto *source = new Text(reading.explanation(), &Palette::secondary, Typography::small);
    source->setWordWrap(true);
    body->addWidget(source);
    if (reading.isAssumed()) {
        auto *link = new ActionButton(tr("Set the context window…"), ActionButton::Link);
        connect(link, &QAbstractButton::clicked, this, [this] {
            closePopovers();
            emit settingsRequested();
        }, Qt::QueuedConnection);
        body->addWidget(link, 0, Qt::AlignLeft);
    }
    m_popover->openAbove();
}

void ChatComposer::showSuggestions()
{
    auto *menu = new QMenu(m_suggest);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto add = [&](const QString &title, const QString &prompt) {
        menu->addAction(title, this, [this, prompt] { appendText(prompt); });
    };
    add(tr("Clarify instructions"), QStringLiteral("Review these instructions for ambiguity and suggest clearer wording "
                                                   "without changing their meaning."));
    add(tr("Find contradictions"), QStringLiteral("Identify contradictory or overlapping instructions in this document "
                                                  "and explain how to resolve them."));
    add(tr("Suggest improvements"), QStringLiteral("Suggest concise, actionable improvements to these instructions while "
                                                   "preserving their intent."));
    menu->popup(m_suggest->mapToGlobal(QPoint(0, -menu->sizeHint().height() - 4)));
}

} // namespace Studio
