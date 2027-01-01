#include "StudioRibbon.h"
#include "StudioTheme.h"
#include "StudioIcons.h"
#include "Editing.h"
#include "markdown/Navigation.h"
#include "markdown/Model.h"
#include "markdown/Properties.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QResizeEvent>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextCursor>
#include <QToolButton>

StudioRibbon::StudioRibbon(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(Studio::Metrics::ribbonHeight);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioRibbon { background-color: %1; border-bottom: 1px solid %2; }")
                      .arg(p.panel.name(), p.lineStrong.name()));
    setAttribute(Qt::WA_StyledBackground, true);

    m_layout = new QHBoxLayout(this);
    m_layout->setSizeConstraint(QLayout::SetNoConstraint);
    m_layout->setContentsMargins(16, 0, 16, 0);
    m_layout->setSpacing(2);
    m_layout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    // ---- History ----
    m_undo = addButton(QStringLiteral("undo"), tr("Undo"), QStringLiteral("undo"));
    m_redo = addButton(QStringLiteral("redo"), tr("Redo"), QStringLiteral("redo"));
    addSeparator();

    // ---- Paragraph style ----
    m_styleButton = new QLabel(tr("Body Text"), this);
    m_styleButton->setObjectName(QStringLiteral("studioRibbonStyleButton"));
    m_styleButton->setCursor(Qt::PointingHandCursor);
    m_styleButton->setFixedWidth(100);
    m_styleButton->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    m_styleMenu = new QMenu(this);
    buildParagraphStyleMenu();
    m_layout->addWidget(m_styleButton);
    addSeparator();

    // ---- Character formatting ----
    m_bold = addButton(QStringLiteral("bold"), tr("Bold"), QStringLiteral("bold"), true);
    m_italic = addButton(QStringLiteral("italic"), tr("Italic"), QStringLiteral("italic"), true);
    m_underline = addButton(QStringLiteral("underline"), tr("Underline"), QStringLiteral("underline"), true);
    m_strike = addButton(QStringLiteral("strike"), tr("Strikethrough"), QStringLiteral("strike"), true);
    m_highlight = addButton(QStringLiteral("highlight"), tr("Highlight"), QStringLiteral("highlight"), true);
    m_code = addButton(QStringLiteral("code"), tr("Inline Code"), QStringLiteral("code"), true);
    m_link = addButton(QStringLiteral("link"), tr("Link"), QStringLiteral("link"));
    addSeparator();

    // ---- Block tools ----
    m_bulletList = addButton(QStringLiteral("list-bullet"), tr("Bullet List"), QStringLiteral("list-bullet"), true);
    m_numberedList = addButton(QStringLiteral("list-numbered"), tr("Numbered List"), QStringLiteral("list-numbered"), true);
    m_taskList = addButton(QStringLiteral("list-task"), tr("Task List"), QStringLiteral("list-task"), true);
    m_outdent = addButton(QStringLiteral("indent-decrease"), tr("Outdent"), QStringLiteral("outdent"));
    m_indent = addButton(QStringLiteral("indent-increase"), tr("Indent"), QStringLiteral("indent"));
    m_quote = addButton(QStringLiteral("quote"), tr("Blockquote"), QStringLiteral("quote"), true);
    m_codeBlock = addButton(QStringLiteral("codeblock"), tr("Code Block"), QStringLiteral("codeblock"), true);
    addSeparator();

    // ---- Insert tools ----
    m_image = addButton(QStringLiteral("photo"), tr("Image"), QString());
    auto *images = new QMenu(m_image);
    connect(images->addAction(tr("Image from File…")), &QAction::triggered, this,
            [this] { emit formatRequested(QStringLiteral("image")); });
    connect(images->addAction(tr("Image from URL…")), &QAction::triggered, this,
            [this] { emit formatRequested(QStringLiteral("image-url")); });
    // Not setMenu: its arrow would be drawn over the icon.
    m_image->disconnect(this);
    connect(m_image, &QToolButton::clicked, this, [this, images] {
        images->popup(m_image->mapToGlobal(QPoint(0, m_image->height())));
    });
    m_table = addButton(QStringLiteral("table"), tr("Table"), QStringLiteral("table"));
    m_divider = addButton(QStringLiteral("divider"), tr("Divider"), QStringLiteral("divider"));
    m_contents = addButton(QStringLiteral("contents"), tr("Table of Contents (needs a first or second level heading)"),
                           QStringLiteral("contents"));
    m_contents->setAccessibleName(tr("Table of Contents"));
    m_lineBreak = addButton(QStringLiteral("corner-down-left"), tr("Line Break (Shift+Enter)"),
                            QStringLiteral("line-break"));
    m_lineBreak->setAccessibleName(tr("Line Break"));

    m_overflow = addButton(QStringLiteral("dots"), tr("More formatting and insert tools"), QString());
    m_overflow->setObjectName(QStringLiteral("ribbonOverflow"));
    m_overflow->setFocusPolicy(Qt::StrongFocus);
    m_overflow->disconnect(this);
    m_overflowMenu = new QMenu(m_overflow);
    connect(m_overflowMenu, &QMenu::aboutToShow, this, &StudioRibbon::populateOverflow);
    connect(m_overflow, &QToolButton::clicked, this, [this] {
        m_overflowMenu->popup(m_overflow->mapToGlobal(QPoint(0, m_overflow->height())));
    });
    m_overflow->hide();
    m_layout->addStretch();

    m_styleButton->installEventFilter(this);
    connect(m_styleMenu, &QMenu::triggered, this, [this](QAction *action) {
        m_styleButton->setText(action->text());
        emit formatRequested(QStringLiteral("heading:") + action->data().toString());
    });
}

void StudioRibbon::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateOverflow();
}

void StudioRibbon::updateOverflow()
{
    const QList<QToolButton *> tools = {m_lineBreak, m_contents, m_divider, m_table, m_image,
                                        m_redo, m_undo, m_codeBlock, m_quote, m_indent,
                                        m_outdent, m_taskList, m_numberedList, m_bulletList};
    for (QToolButton *button : tools)
        button->show();
    m_overflow->hide();
    m_layout->invalidate();
    for (QToolButton *button : tools) {
        if (m_layout->sizeHint().width() <= width())
            break;
        m_overflow->show();
        button->hide();
        m_layout->invalidate();
    }
}

void StudioRibbon::populateOverflow()
{
    m_overflowMenu->clear();
    const QList<QToolButton *> tools = {m_undo, m_redo, m_bulletList, m_numberedList, m_taskList,
                                        m_outdent, m_indent, m_quote, m_codeBlock, m_image,
                                        m_table, m_divider, m_contents, m_lineBreak};
    for (QToolButton *button : tools) {
        if (!button->isHidden())
            continue;
        if (button == m_image) {
            QMenu *images = m_overflowMenu->addMenu(button->icon(), tr("Image"));
            images->setEnabled(button->isEnabled());
            connect(images->addAction(tr("Image from File…")), &QAction::triggered, this,
                    [this] { emit formatRequested(QStringLiteral("image")); });
            connect(images->addAction(tr("Image from URL…")), &QAction::triggered, this,
                    [this] { emit formatRequested(QStringLiteral("image-url")); });
            continue;
        }
        QAction *action = m_overflowMenu->addAction(button->icon(), button->accessibleName());
        action->setEnabled(button->isEnabled());
        action->setCheckable(button->isCheckable());
        action->setChecked(button->isChecked());
        connect(action, &QAction::triggered, button, &QToolButton::click);
    }
}

QToolButton *StudioRibbon::addButton(const QString &iconName, const QString &tooltip,
                                       const QString &command, bool checkable)
{
    auto *button = new QToolButton(this);
    const Studio::Palette p = Studio::currentPalette();
    button->setIcon(Studio::icon(iconName, p.bodyInk, Studio::Metrics::toolIcon));
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setIconSize(QSize(Studio::Metrics::toolIcon, Studio::Metrics::toolIcon));
    button->setFixedSize(Studio::Metrics::toolSize, Studio::Metrics::toolSize);
    button->setFocusPolicy(Qt::NoFocus);
    button->setCursor(Qt::PointingHandCursor);
    button->setCheckable(checkable);
    button->setProperty("command", command);
    button->setProperty("iconName", iconName);
    m_layout->addWidget(button);
    connect(button, &QToolButton::clicked, this, [this, command] {
        emit formatRequested(command);
    });
    return button;
}

QFrame *StudioRibbon::addSeparator()
{
    auto *line = new QFrame(this);
    line->setFrameShape(QFrame::NoFrame);
    line->setProperty("studioHairline", QStringLiteral("vertical"));
    m_layout->addWidget(line);
    return line;
}

void StudioRibbon::buildParagraphStyleMenu()
{
    m_styleMenu->clear();
    QAction *body = m_styleMenu->addAction(tr("Body Text"));
    body->setData(QStringLiteral("0"));
    m_styleMenu->addSeparator();
    for (int level = 1; level <= 6; ++level) {
        QAction *a = m_styleMenu->addAction(tr("Heading %1").arg(level));
        a->setData(QString::number(level));
        QFont f = a->font();
        f.setBold(true);
        a->setFont(f);
    }
}

void StudioRibbon::setEditor(QTextEdit *editor)
{
    m_editor = editor;
    refreshState();
}

void StudioRibbon::refreshState()
{
    if (!m_editor)
        return;

    const QTextCursor cursor = m_editor->textCursor();
    const Studio::Palette p = Studio::currentPalette();

    // Check actual token state, not just visual format, so the button
    // reflects the Markdown that will be written on save.
    const bool isBold = Editing::hasInlineToken(cursor, Editing::Token::strong);
    const bool isItalic = Editing::hasInlineToken(cursor, Editing::Token::emphasis);
    const bool isStrike = Editing::hasInlineToken(cursor, Editing::Token::strike);
    const bool isHighlight = Editing::hasInlineToken(cursor, Editing::Token::highlight);
    const bool isCode = Editing::hasInlineToken(cursor, Editing::Token::code);
    const bool isUnderline = Editing::hasInlineToken(cursor, Editing::Token::underline);

    m_underline->setChecked(isUnderline);
    m_bold->setChecked(isBold);
    m_italic->setChecked(isItalic);
    m_strike->setChecked(isStrike);
    m_highlight->setChecked(isHighlight);
    m_code->setChecked(isCode);

    // Sync block-level state and paragraph style label from the current block.
    const QTextBlockFormat bf = cursor.block().blockFormat();
    const int kind = bf.intProperty(md::BlockKind);
    const int marker = bf.intProperty(md::BlockMarkerKind);
    int quoteKey = 0;

    const bool isBullet = (marker == int(md::MarkerBullet));
    const bool isNumbered = (marker == int(md::MarkerNumbered));
    const bool isTask = (marker == int(md::MarkerTask));
    const bool isQuote = md::quoteDepthOfPath(bf.property(md::BlockPath).toStringList(), &quoteKey) > 0;
    const bool isCodeBlock = (kind == int(md::Block::CodeBlock));

    m_bulletList->setChecked(isBullet);
    m_numberedList->setChecked(isNumbered);
    m_taskList->setChecked(isTask);
    m_quote->setChecked(isQuote);
    m_codeBlock->setChecked(isCodeBlock);

    if (kind == int(md::Block::Heading)) {
        const int level = qBound(1, bf.intProperty(md::BlockLevel), 6);
        m_styleButton->setText(tr("Heading %1").arg(level));
    } else {
        m_styleButton->setText(tr("Body Text"));
    }

    // Update icon tint for checked state.
    auto updateIcon = [&](QToolButton *btn, bool active) {
        btn->setIcon(Studio::icon(btn->property("iconName").toString(),
                                  active ? p.accent : p.bodyInk,
                                  Studio::Metrics::toolIcon));
    };
    updateIcon(m_bold, isBold);
    updateIcon(m_italic, isItalic);
    updateIcon(m_strike, isStrike);
    updateIcon(m_highlight, isHighlight);
    updateIcon(m_code, isCode);
    updateIcon(m_underline, isUnderline);
    updateIcon(m_bulletList, isBullet);
    updateIcon(m_numberedList, isNumbered);
    updateIcon(m_taskList, isTask);
    updateIcon(m_quote, isQuote);
    updateIcon(m_codeBlock, isCodeBlock);

    // Lists nest under the item before them; what isn't in one can't.
    const bool inList = marker != int(md::MarkerNone);
    m_indent->setEnabled(m_formattingEnabled && inList);
    m_outdent->setEnabled(m_formattingEnabled && inList);
    QTextDocument *doc = m_editor->document();
    if (m_contentsDocument != doc || m_contentsRevision != doc->revision()) {
        m_contentsDocument = doc;
        m_contentsRevision = doc->revision();
        m_hasContents = md::hasContents(doc);
    }
    m_contents->setEnabled(m_formattingEnabled && m_hasContents);

    m_undo->setEnabled(m_editor->document()->isUndoAvailable());
    m_redo->setEnabled(m_editor->document()->isRedoAvailable());
}

void StudioRibbon::setFormattingEnabled(bool enabled)
{
    m_formattingEnabled = enabled;
    for (QToolButton *b : {m_bold, m_italic, m_underline, m_strike, m_highlight, m_code, m_link,
                           m_bulletList, m_numberedList, m_taskList, m_quote,
                           m_codeBlock, m_image, m_table, m_divider, m_contents, m_lineBreak,
                           m_indent, m_outdent})
        b->setEnabled(enabled);
    m_styleButton->setEnabled(enabled);
    refreshState();
}

void StudioRibbon::refreshTheme()
{
    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioRibbon { background-color: %1; border-bottom: 1px solid %2; }")
                      .arg(p.chrome.name(), p.line.name()));
    for (QToolButton *b : {m_bold, m_italic, m_underline, m_strike, m_highlight, m_code, m_link,
                           m_bulletList, m_numberedList, m_taskList, m_quote,
                           m_codeBlock, m_image, m_table, m_divider, m_contents, m_lineBreak,
                           m_indent, m_outdent, m_undo, m_redo, m_overflow}) {
        if (b)
            b->setIcon(Studio::icon(b->property("iconName").toString(),
                                    p.bodyInk, Studio::Metrics::toolIcon));
    }
    refreshState();
}

bool StudioRibbon::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_styleButton && m_formattingEnabled
        && event->type() == QEvent::MouseButtonPress) {
        m_styleMenu->exec(m_styleButton->mapToGlobal(QPoint(0, m_styleButton->height())));
        return true;
    }
    return QWidget::eventFilter(watched, event);
}
