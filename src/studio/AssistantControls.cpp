#include "AssistantControls.h"

#include "StudioIcons.h"
#include "StudioPaneComponents.h"
#include "ai/ContextBudget.h"
#include "markdown/Parser.h"

#include <QHBoxLayout>
#include <QLocale>
#include <QPainter>
#include <QScreen>
#include <QStyle>
#include <QTextBlock>
#include <QTextDocument>

#include <cmath>

namespace Studio {

namespace {

constexpr int kLineHeight = 125; // percent
constexpr int kThumbnailRadius = 3;

void insertInlines(QTextCursor &cursor, const md::Inlines &inlines, const QTextCharFormat &format)
{
    for (const md::Inline &part : inlines) {
        QTextCharFormat inner = format;
        switch (part.kind) {
        case md::Inline::Text:
        case md::Inline::Image:
            cursor.insertText(part.text, format);
            continue;
        case md::Inline::SoftBreak:
        case md::Inline::HardBreak:
            cursor.insertText(QString(QChar::LineSeparator), format);
            continue;
        case md::Inline::Code:
            inner.setFontFamilies(Typography::mono(Typography::small).families());
            inner.setBackground(currentPalette().fill);
            cursor.insertText(part.text, inner);
            continue;
        case md::Inline::Emphasis: inner.setFontItalic(true); break;
        case md::Inline::Strong: inner.setFontWeight(QFont::DemiBold); break;
        case md::Inline::Strike: inner.setFontStrikeOut(true); break;
        case md::Inline::Highlight: inner.setBackground(currentPalette().highlight); break;
        case md::Inline::Underline:
        case md::Inline::Link: inner.setFontUnderline(true); break;
        }
        insertInlines(cursor, part.children, inner);
    }
}

} // namespace

// ------------------------------------------------------------------- surfaces

Surface::Surface(Tint fill, Tint border, QWidget *parent) : QWidget(parent), m_fill(fill), m_border(border) {}

void Surface::setBorder(Tint border)
{
    m_border = border;
    update();
}

void Surface::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(m_border ? QPen(c.*m_border, 1) : QPen(Qt::NoPen));
    p.setBrush(c.*m_fill);
    p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), Metrics::cardRadius, Metrics::cardRadius);
}

// ----------------------------------------------------------------------- text

SelectableText::SelectableText(Tint tint, qreal size, QWidget *parent)
    : QTextEdit(parent), m_tint(tint), m_size(size)
{
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setFocusPolicy(Qt::ClickFocus);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    // A fixed height would be capped at the size hint, which is one line.
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}

void SelectableText::setPlain(const QString &text) { set(Plain, text); }
void SelectableText::setCode(const QString &text) { set(Code, text); }
void SelectableText::setMarkdown(const QString &text, bool bold) { set(bold ? BoldMarkdown : Markdown, text); }

void SelectableText::set(Mode mode, const QString &text)
{
    if (m_applied.isValid() && mode == m_mode && text == m_text)
        return;
    m_mode = mode;
    m_text = text;
    render();
}

void SelectableText::render()
{
    const Palette c = currentPalette();
    m_applied = c.*m_tint;
    QTextCharFormat format;
    format.setFont(m_mode == Code ? Typography::mono(Typography::small)
                                  : Typography::ui(m_size, m_mode == BoldMarkdown ? QFont::DemiBold : QFont::Normal));
    format.setForeground(m_applied);
    QTextBlockFormat block;
    block.setLineHeight(kLineHeight, QTextBlockFormat::ProportionalHeight);

    document()->setDefaultFont(format.font());
    clear();
    QTextCursor cursor(document());
    cursor.setBlockFormat(block);
    cursor.setBlockCharFormat(format);
    if (m_mode == Markdown || m_mode == BoldMarkdown)
        insertInlines(cursor, md::parseInlines(m_text), format);
    else
        cursor.insertText(m_text, format);
    m_measuredWidth = -1;
    updateGeometry();
}

int SelectableText::heightForWidth(int width) const
{
    if (width == m_measuredWidth)
        return m_measuredHeight;
    QTextDocument *text = document();
    const qreal current = text->textWidth();
    text->setTextWidth(qMax(1, width));
    m_measuredWidth = width;
    m_measuredHeight = int(std::ceil(text->size().height()));
    text->setTextWidth(current);
    return m_measuredHeight;
}

QSize SelectableText::sizeHint() const
{
    QTextDocument *text = document();
    const qreal current = text->textWidth();
    text->setTextWidth(-1);
    const int width = int(std::ceil(text->idealWidth())) + 1;
    text->setTextWidth(current);
    return {width, heightForWidth(width)};
}

void SelectableText::changeEvent(QEvent *event)
{
    QTextEdit::changeEvent(event);
    if ((event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange) && m_applied.isValid()
        && m_applied != currentPalette().*m_tint)
        render();
}

// -------------------------------------------------------------------- buttons

QuietButton::QuietButton(const QString &iconName, const QString &text, const QString &help, QWidget *parent)
    : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setContent(iconName, text, help);
}

void QuietButton::setContent(const QString &iconName, const QString &text, const QString &help)
{
    m_icon = iconName;
    setText(text);
    setToolTip(help);
    setAccessibleName(text);
    setAccessibleDescription(help);
    updateGeometry();
    update();
}

void QuietButton::setTint(Tint tint)
{
    m_tint = tint;
    update();
}

void QuietButton::setMenuArrow(bool shown)
{
    m_menuArrow = shown;
    updateGeometry();
}

void QuietButton::setFlush(bool flush)
{
    m_flush = flush;
    updateGeometry();
}

QSize QuietButton::minimumSizeHint() const
{
    const int label = QFontMetrics(Typography::ui(Typography::small, QFont::Medium)).horizontalAdvance(text()) + 1;
    return {label + (m_flush ? 0 : 2 * 6) + (m_menuArrow ? 16 : 0), Metrics::compactSize};
}

QSize QuietButton::sizeHint() const
{
    return minimumSizeHint() + QSize(Metrics::compactIcon + Spacing::detail, 0);
}

void QuietButton::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool hover = underMouse() && isEnabled();
    if (!m_flush && (hover || isChecked() || isDown())) {
        p.setPen(Qt::NoPen);
        p.setBrush(isDown() || isChecked() ? c.selected : c.hover);
        p.drawRoundedRect(rect(), Metrics::controlRadius, Metrics::controlRadius);
    }
    const QColor ink = !isEnabled() ? c.tertiary : isChecked() ? c.accent
        : hover && m_tint == &Palette::secondary ? c.ink : c.*m_tint;
    p.setFont(Typography::ui(Typography::small, QFont::Medium));
    const int label = p.fontMetrics().horizontalAdvance(text()) + 1;
    const int icon = width() >= sizeHint().width() ? Metrics::compactIcon + Spacing::detail : 0;
    const int arrow = m_menuArrow ? 16 : 0;
    int x = (width() - label - icon - arrow) / 2;
    if (icon)
        paintIcon(p, QPointF(x, (height() - Metrics::compactIcon) / 2), m_icon, ink, Metrics::compactIcon);
    x += icon;
    p.setPen(ink);
    p.drawText(QRect(x, 0, label, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    if (arrow)
        paintIcon(p, QPointF(x + label + 4, (height() - 12) / 2), QStringLiteral("chevron"), ink, 12);
    if (hasFocus()) {
        p.setPen(QPen(c.accent, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), Metrics::controlRadius, Metrics::controlRadius);
    }
}

ChangeCounts::ChangeCounts(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void ChangeCounts::setCounts(int insertions, int deletions)
{
    m_added = QLatin1Char('+') + QLocale().toString(insertions);
    m_removed = QChar(0x2212) + QLocale().toString(deletions);
    setAccessibleName(tr("%1 lines added, %2 lines removed").arg(insertions).arg(deletions));
    updateGeometry();
    update();
}

QSize ChangeCounts::sizeHint() const
{
    const QFontMetrics metrics(Typography::mono(Typography::small, QFont::DemiBold));
    return {metrics.horizontalAdvance(m_added) + 6 + metrics.horizontalAdvance(m_removed) + 1, metrics.height()};
}

void ChangeCounts::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setFont(Typography::mono(Typography::small, QFont::DemiBold));
    p.setPen(c.added);
    p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, m_added);
    p.setPen(c.removed);
    p.drawText(rect().adjusted(p.fontMetrics().horizontalAdvance(m_added) + 6, 0, 0, 0),
               Qt::AlignLeft | Qt::AlignVCenter, m_removed);
}

// ---------------------------------------------------------------- attachments

AttachmentThumbnail::AttachmentThumbnail(const ai::Attachment &attachment, const QByteArray &imageData, int size,
                                         QWidget *parent)
    : QWidget(parent)
{
    setFixedSize(size, size);
    if (!attachment.isImage())
        return;
    const qreal ratio = 2;
    QImage image = QImage::fromData(imageData);
    if (image.isNull())
        return;
    const int side = int(size * ratio);
    image = image.scaled(side, side, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    m_image = QPixmap::fromImage(image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side));
    m_image.setDevicePixelRatio(ratio);
}

void AttachmentThumbnail::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_image.isNull()) {
        const int icon = qMin(width(), Metrics::compactIcon);
        paintIcon(p, QPointF((width() - icon) / 2, (height() - icon) / 2), QStringLiteral("page"),
                  currentPalette().secondary, icon);
        return;
    }
    QBrush brush(m_image);
    p.setPen(Qt::NoPen);
    p.setBrush(brush);
    p.drawRoundedRect(rect(), kThumbnailRadius, kThumbnailRadius);
}

AttachmentChip::AttachmentChip(const ai::Attachment &attachment, const QByteArray &imageData,
                               const QString &removeHelp, QWidget *parent)
    : Surface(&Palette::page, &Palette::line, parent)
{
    setFixedHeight(26);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setToolTip(tr("%1 · about %2 tokens")
                   .arg(attachment.filename.toHtmlEscaped(), QLocale().toString(attachment.estimatedTokens())));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 0, removeHelp.isEmpty() ? 8 : 4, 0);
    layout->setSpacing(6);
    layout->addWidget(new AttachmentThumbnail(attachment, imageData, 18));
    auto *name = new Text({}, &Palette::ink, Typography::small);
    name->setTextFormat(Qt::PlainText);
    name->setText(QFontMetrics(name->font()).elidedText(attachment.filename, Qt::ElideMiddle, 140));
    layout->addWidget(name);
    if (!removeHelp.isEmpty()) {
        auto *remove = new IconButton(QStringLiteral("close"), removeHelp, nullptr, 18, 12);
        connect(remove, &QAbstractButton::clicked, this, &AttachmentChip::removed);
        layout->addWidget(remove);
    }
}

// -------------------------------------------------------------------- context

ContextReading::ContextReading(const ai::Settings &settings, const ai::Configuration &configuration,
                               const std::optional<ai::TokenUsage> &used)
    : resolution(settings.context(configuration)), usage(used)
{
    const ai::ContextBudget budget{resolution.tokens, settings.maxCompletionTokens(configuration)};
    available = budget.availablePromptTokens();
    reserved = budget.completionReserve();
}

double ContextReading::fraction() const
{
    return usage && available > 0 ? qMin(1.0, double(usage->promptTokens) / available) : -1;
}

Tint ContextReading::tint() const
{
    if (isAssumed())
        return &Palette::secondary;
    return fraction() < .75 ? &Palette::accent : fraction() < .9 ? &Palette::warning : &Palette::removed;
}

QString ContextReading::label() const
{
    if (isAssumed())
        return QStringLiteral("?");
    return fraction() < 0 ? QString() : IconView::tr("%1%").arg(qRound(fraction() * 100));
}

QString ContextReading::usedLine() const
{
    if (!usage)
        return IconView::tr("Nothing sent yet · %1 available").arg(compactCount(available));
    return (usage->estimated ? IconView::tr("About %1 of %2 used") : IconView::tr("%1 of %2 used"))
        .arg(compactCount(usage->promptTokens), compactCount(available));
}

QString ContextReading::explanation() const
{
    switch (resolution.source) {
    case ai::ContextResolution::UserOverride: return IconView::tr("You set this window in Settings.");
    case ai::ContextResolution::Catalog: return IconView::tr("Reported by the model catalog.");
    case ai::ContextResolution::Matched: return IconView::tr("Matched to a known model with the same name.");
    case ai::ContextResolution::Assumed: break;
    }
    return IconView::tr("This model’s window is unknown, so a cautious %1 tokens is assumed. If it supports more, "
                        "set its real limit in Settings.")
        .arg(QLocale().toString(resolution.tokens));
}

QString ContextReading::tooltip() const
{
    const QLocale locale;
    if (isAssumed())
        return IconView::tr("Context window unknown. Assuming %1 tokens.").arg(locale.toString(resolution.tokens));
    if (!usage)
        return IconView::tr("Context window: %1 tokens").arg(locale.toString(resolution.tokens));
    return IconView::tr("Context: %1 of %2 input tokens used (%3)")
        .arg(locale.toString(usage->promptTokens), locale.toString(available), label());
}

void drawContextRing(QPainter &painter, const QRectF &rect, qreal lineWidth, const ContextReading &reading)
{
    const Palette c = currentPalette();
    const QRectF ring = rect.adjusted(lineWidth / 2, lineWidth / 2, -lineWidth / 2, -lineWidth / 2);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    QPen track(c.lineStrong, lineWidth);
    if (reading.isAssumed())
        track.setDashPattern({.8, 1.2});
    painter.setPen(track);
    painter.drawEllipse(ring);
    if (reading.fraction() > 0) {
        painter.setPen(QPen(c.*reading.tint(), lineWidth, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, 90 * 16, -int(reading.fraction() * 360 * 16));
    }
    painter.restore();
}

// ------------------------------------------------------------------- popovers

Popover::Popover(QWidget *anchor, int width) : QFrame(anchor, Qt::Popup), m_anchor(anchor)
{
    setAttribute(Qt::WA_DeleteOnClose);
    // A click on the anchor closes this without opening it again.
    setAttribute(Qt::WA_NoMouseReplay);
    setFixedWidth(width);
    m_body = new QVBoxLayout(this);
    m_body->setContentsMargins(8, 8, 8, 8);
    m_body->setSpacing(2);
}

void Popover::openBelow()
{
    m_above = false;
    place();
    show();
    fit();
}

void Popover::openAbove()
{
    m_above = true;
    place();
    show();
    fit();
}

void Popover::fit()
{
    m_body->activate();
    place();
}

void Popover::place()
{
    setFixedHeight(m_body->hasHeightForWidth() ? m_body->totalHeightForWidth(width()) : m_body->totalSizeHint().height());
    QPoint at = m_anchor->mapToGlobal(QPoint(0, m_above ? -height() - 4 : m_anchor->height() + 4));
    const QRect screen = m_anchor->screen()->availableGeometry();
    at.setX(qBound(screen.left() + 4, at.x(), qMax(screen.left() + 4, screen.right() - width() - 4)));
    at.setY(qBound(screen.top() + 4, at.y(), qMax(screen.top() + 4, screen.bottom() - height() - 4)));
    move(at);
}

void Popover::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setPen(c.lineStrong);
    p.setBrush(c.page);
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

PopoverRow::PopoverRow(const QString &name, QWidget *parent) : QAbstractButton(parent)
{
    setAccessibleName(name);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize PopoverRow::sizeHint() const
{
    const int content = layout() ? layout()->sizeHint().height() : 0;
    return {120, qMax(content, int(Metrics::fieldHeight))};
}

void PopoverRow::paintEvent(QPaintEvent *)
{
    if (!isChecked() && !underMouse() && !hasFocus())
        return;
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? c.selected : c.hover);
    p.drawRoundedRect(rect(), Metrics::rowRadius, Metrics::rowRadius);
}

} // namespace Studio
