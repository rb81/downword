#include "StudioPaneComponents.h"

#include "AppPreferences.h"

#include "StudioIcons.h"

#include <QFileDialog>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>
#include <utility>

using namespace Studio;

namespace {

// Local hover/press wash for the small icon buttons inside panes. Set
// directly on the button so it wins over the application stylesheet.
QString iconButtonStyleSheet(const Palette &p)
{
    return QStringLiteral(
               "QToolButton { border: none; background: transparent; border-radius: 4px; padding: 0px; }"
               "QToolButton:hover { background-color: %1; }"
               "QToolButton:pressed { background-color: %2; }")
        .arg(p.hover.name(), p.fill.name());
}

QToolButton *makeIconButton(const QString &iconName, const QString &help, int iconSize, int buttonSize,
                            QWidget *parent)
{
    auto *button = new QToolButton(parent);
    const Palette p = currentPalette();
    button->setIcon(Studio::icon(iconName, p.secondary, iconSize));
    button->setIconSize(QSize(iconSize, iconSize));
    button->setFixedSize(buttonSize, buttonSize);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(help);
    button->setAccessibleName(help);
    stylePaneIconButton(button);
    return button;
}

} // namespace

void stylePaneIconButton(QToolButton *button)
{
    button->setStyleSheet(iconButtonStyleSheet(currentPalette()));
}

// ---------------------------------------------------------------- StudioPane

StudioPane::StudioPane(const QString &title, QWidget *parent) : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // Header: title on the left, close on the right, shared height so
    // switching panes never moves the content below it.
    auto *header = new QWidget(this);
    header->setFixedHeight(Metrics::paneHeaderHeight);
    m_header = new QHBoxLayout(header);
    m_header->setContentsMargins(Metrics::paneHeaderLeading, 0, Metrics::paneButtonInset, 0);
    m_header->setSpacing(8);

    m_titleLabel = new QLabel(title, header);
    m_titleLabel->setObjectName(QStringLiteral("studioPaneTitle")); // app QSS styles this
    m_header->addWidget(m_titleLabel);
    m_header->addStretch(1);

    m_closeButton = makeIconButton(QStringLiteral("close"), tr("Close panel"), Metrics::actionIcon,
                                   Metrics::actionSize, header);
    connect(m_closeButton, &QToolButton::clicked, this, &StudioPane::closeRequested);
    m_header->addWidget(m_closeButton);

    outer->addWidget(header);
    outer->addWidget(new Hairline(this));

    auto *content = new QWidget(this);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_content = new QVBoxLayout(content);
    m_content->setContentsMargins(0, 0, 0, 0);
    m_content->setSpacing(0);
    outer->addWidget(content, 1);
}

void StudioPane::setHeaderWidget(QWidget *widget, int padding)
{
    m_titleLabel->hide();
    m_titleLabel->setContentsMargins(padding, 0, 0, 0);
    m_header->setContentsMargins(Metrics::paneHeaderLeading - padding, 0, Metrics::paneButtonInset, 0);
    m_header->insertWidget(0, widget);
}

void StudioPane::setTitleShown(bool shown)
{
    m_titleLabel->setVisible(shown);
}

void StudioPane::addHeaderAction(QWidget *widget)
{
    m_header->insertWidget(m_header->count() - 1, widget);
}

void StudioPane::setTitle(const QString &title)
{
    m_titleLabel->setText(title);
}

void StudioPane::refreshTheme()
{
    const Palette p = currentPalette();
    if (m_closeButton) {
        m_closeButton->setIcon(Studio::icon(QStringLiteral("close"), p.secondary, Metrics::actionIcon));
        m_closeButton->setStyleSheet(iconButtonStyleSheet(p));
    }
    for (auto *field : findChildren<SearchField *>())
        field->refreshTheme();
    for (auto *st : findChildren<SectionTitle *>())
        st->refreshTheme();
    for (auto *en : findChildren<EmptyNote *>())
        en->refreshTheme();
    for (auto *btn : findChildren<SecondaryButton *>())
        btn->refreshTheme();
    for (auto *hl : findChildren<Hairline *>())
        hl->update();
    update();
}

// ---------------------------------------------------------------- SearchField

SearchField::SearchField(const QString &placeholder, QWidget *parent) : QWidget(parent)
{
    setFixedHeight(Metrics::fieldHeight);
    const Palette p = currentPalette();

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 0, 4, 0);
    layout->setSpacing(8);

    m_icon = new QLabel(this);
    m_icon->setPicture(Studio::picture(QStringLiteral("search"), p.secondary, Metrics::actionIcon));
    m_icon->setFixedSize(Metrics::actionIcon, Metrics::actionIcon);
    layout->addWidget(m_icon);

    m_edit = new QLineEdit(this);
    m_edit->setFrame(false);
    m_edit->setPlaceholderText(placeholder);
    m_edit->setStyleSheet(QStringLiteral(
                              "QLineEdit { background: transparent; border: none; padding: 0px; margin: 0px;"
                              " color: %1; font-size: %2pt; selection-background-color: %3; }")
                              .arg(p.ink.name())
                              .arg(Typography::body)
                              .arg(p.textSelection.name()));
    m_edit->installEventFilter(this);
    layout->addWidget(m_edit, 1);

    m_clear = makeIconButton(QStringLiteral("close"), tr("Clear"), Metrics::compactIcon,
                             Metrics::compactSize, this);
    m_clear->hide();
    layout->addWidget(m_clear);

    connect(m_edit, &QLineEdit::textChanged, this, [this](const QString &text) {
        updateClearVisibility();
        emit textChanged(text);
    });
    connect(m_edit, &QLineEdit::returnPressed, this, &SearchField::returnPressed);
    connect(m_clear, &QToolButton::clicked, this, &SearchField::clear);
}

void SearchField::refreshTheme()
{
    const Palette p = currentPalette();
    m_icon->setPicture(Studio::picture(QStringLiteral("search"), p.secondary, Metrics::actionIcon));
    m_edit->setStyleSheet(QStringLiteral(
                              "QLineEdit { background: transparent; border: none; padding: 0px; margin: 0px;"
                              " color: %1; font-size: %2pt; selection-background-color: %3; }")
                              .arg(p.ink.name())
                              .arg(Typography::body)
                              .arg(p.textSelection.name()));
    m_clear->setIcon(Studio::icon(QStringLiteral("close"), p.secondary, Metrics::compactIcon));
    m_clear->setStyleSheet(iconButtonStyleSheet(p));
    update();
}

QString SearchField::text() const
{
    return m_edit->text();
}

void SearchField::setText(const QString &text)
{
    m_edit->setText(text);
}

void SearchField::clear()
{
    m_edit->clear();
    m_edit->setFocus();
}

void SearchField::addTrailingWidget(QWidget *widget)
{
    layout()->addWidget(widget);
}

void SearchField::setIconVisible(bool visible)
{
    m_icon->setVisible(visible);
}

void SearchField::focusField()
{
    m_edit->setFocus();
}

void SearchField::updateClearVisibility()
{
    m_clear->setVisible(!m_edit->text().isEmpty());
}

bool SearchField::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit) {
        if (event->type() == QEvent::FocusIn) {
            m_focused = true;
            update();
        } else if (event->type() == QEvent::FocusOut) {
            m_focused = false;
            update();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SearchField::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    const Palette p = currentPalette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(p.page);
    painter.setPen(QPen(m_focused ? p.accent : p.line, 1));
    painter.drawRoundedRect(r, Metrics::rowRadius, Metrics::rowRadius);
}

// ---------------------------------------------------------------- PaneRow

PaneRow::PaneRow(QWidget *parent) : QWidget(parent)
{
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    setFocusPolicy(Qt::TabFocus);
    const Palette p = currentPalette();

    m_layout = new QHBoxLayout(this);
    m_layout->setSpacing(10);
    m_layout->setContentsMargins(Spacing::control, Spacing::control, Spacing::control,
                                 Spacing::control);

    m_leading = new QLabel(this);
    m_leading->setFixedSize(Metrics::actionIcon, Metrics::actionIcon);
    m_layout->addWidget(m_leading);

    auto *textColumn = new QVBoxLayout;
    textColumn->setContentsMargins(0, 0, 0, 0);
    textColumn->setSpacing(Spacing::detail);

    auto *titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    m_title = new ElidedLabel(this);
    // Font size and weight live in widget-local QSS: the application
    // stylesheet's global QWidget rule forces a font-size on every widget,
    // which overrides QFont set via setFont() but loses to a widget's own
    // style sheet.
    m_title->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; font-weight: 500;")
                               .arg(p.ink.name())
                               .arg(Typography::rowTitle));
    // Preferred keeps the sizeHint when space allows; the explicit zero
    // minimum lets the layout shrink (and elide) long titles instead of
    // overflowing the row.
    m_title->setMinimumWidth(0);
    titleRow->addWidget(m_title);

    m_dot = new QLabel(this);
    m_dot->setFixedSize(6, 6);
    m_dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 3px;").arg(p.accent.name()));
    m_dot->hide();
    titleRow->addWidget(m_dot);
    titleRow->addStretch(1);
    m_titleRow = titleRow;

    textColumn->addLayout(titleRow);

    m_subtitle = new ElidedLabel(this);
    m_subtitle->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                  .arg(p.secondary.name())
                                  .arg(Typography::small));
    m_subtitle->setMinimumWidth(0);
    m_subtitle->hide();
    textColumn->addWidget(m_subtitle);

    m_layout->addLayout(textColumn, 1);
}

void PaneRow::setLeadingIcon(const QString &iconName, const QColor &color, int size)
{
    m_leading->setText(QString());
    m_leading->setPicture(Studio::picture(iconName, color, size));
    m_leading->setFixedSize(size, size);
}

void PaneRow::setLeadingText(const QString &text)
{
    m_leading->setPixmap(QPixmap());
    m_leading->setMinimumSize(0, 0);
    m_leading->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    m_leading->setText(text);
}

void PaneRow::setTitle(const QString &title)
{
    m_title->setFullText(title);
}

void PaneRow::setTitleHtml(const QString &html)
{
    m_title->setRichText(html);
    // Wrapping text takes the whole row rather than sharing it with the spacer.
    m_titleRow->setStretchFactor(m_title, 1000);
}

void PaneRow::setSubtitle(const QString &subtitle)
{
    m_subtitle->setFullText(subtitle);
    m_subtitle->setVisible(!subtitle.isEmpty());
}

void PaneRow::setEdited(bool edited)
{
    m_dot->setVisible(edited);
}

void PaneRow::setIndent(int px)
{
    m_indent = px;
    const int right = m_trailing ? Spacing::detail + Metrics::compactSize + Spacing::detail
                                 : Spacing::control + m_controlsRoom;
    m_layout->setContentsMargins(Spacing::control + m_indent, Spacing::control, right,
                                 Spacing::control);
}

void PaneRow::setControlsRoom(int px)
{
    m_controlsRoom = px;
    setIndent(m_indent);
}

void PaneRow::setControls(QWidget *controls)
{
    if (m_controls) {
        m_controls->hide();
        m_controls->deleteLater();
    }
    m_controls = controls;
    if (!controls)
        return;
    controls->setParent(this);
    controls->adjustSize();
    controls->move(width() - Spacing::detail - controls->width(), (height() - controls->height()) / 2);
    controls->show();
}

void PaneRow::setTrailingIcon(const QString &iconName, const QString &help)
{
    if (!m_trailing) {
        // Placed by hand: in the layout it would set the row's height.
        m_trailing = makeIconButton(iconName, help, Metrics::compactIcon, Metrics::compactSize, this);
        m_trailing->installEventFilter(this);
        connect(m_trailing, &QToolButton::clicked, this, &PaneRow::trailingClicked);
        setIndent(m_indent);
    }
    updateTrailingVisibility();
}

void PaneRow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_trailing)
        m_trailing->move(width() - Spacing::detail - m_trailing->width(),
                         (height() - m_trailing->height()) / 2);
    if (m_controls)
        m_controls->move(width() - Spacing::detail - m_controls->width(), (height() - m_controls->height()) / 2);
}

void PaneRow::setSelected(bool selected)
{
    if (m_selected == selected)
        return;
    m_selected = selected;
    update();
    emit selectionChanged(selected);
}

void PaneRow::updateTrailingVisibility()
{
    if (m_trailing)
        m_trailing->setVisible(m_hover || hasFocus() || m_trailing->hasFocus());
}

void PaneRow::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    const Palette p = currentPalette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_selected || m_hover) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_selected ? p.selected : p.hover);
        painter.drawRoundedRect(QRectF(rect()), Metrics::rowRadius, Metrics::rowRadius);
    }
    if (hasFocus()) {
        painter.setPen(p.accent);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), Metrics::rowRadius,
                                Metrics::rowRadius);
    }
}

void PaneRow::mousePressEvent(QMouseEvent *event)
{
    m_pressed = event->button() == Qt::LeftButton;
    event->setAccepted(m_pressed);
}

void PaneRow::mouseReleaseEvent(QMouseEvent *event)
{
    if (std::exchange(m_pressed, false) && rect().contains(event->position().toPoint()))
        emit clicked();
}

void PaneRow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space)
        emit clicked();
    else
        QWidget::keyPressEvent(event);
}

void PaneRow::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    updateTrailingVisibility();
    update();
}

void PaneRow::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    updateTrailingVisibility();
    update();
}

bool PaneRow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_trailing && event->type() == QEvent::FocusOut)
        QMetaObject::invokeMethod(this, &PaneRow::updateTrailingVisibility, Qt::QueuedConnection);
    return QWidget::eventFilter(watched, event);
}

void PaneRow::enterEvent(QEnterEvent *event)
{
    m_hover = true;
    updateTrailingVisibility();
    update();
    QWidget::enterEvent(event);
}

void PaneRow::leaveEvent(QEvent *event)
{
    m_hover = false;
    updateTrailingVisibility();
    update();
    QWidget::leaveEvent(event);
}

// ---------------------------------------------------------------- SectionTitle

SectionTitle::SectionTitle(const QString &text, QWidget *parent) : QLabel(text, parent)
{
    setContentsMargins(Spacing::control, 0, Spacing::control, Spacing::detail);
    refreshTheme();
}

void SectionTitle::refreshTheme()
{
    const Palette p = currentPalette();
    setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                      .arg(p.secondary.name())
                      .arg(Typography::sectionLabel));
}

// ---------------------------------------------------------------- EmptyNote

EmptyNote::EmptyNote(const QString &text, bool standalone, QWidget *parent)
    : QLabel(text, parent), m_standalone(standalone)
{
    setWordWrap(true);
    setIndent(0); // a styled label otherwise adds its own
    setAlignment(Qt::AlignLeft | Qt::AlignTop);
    setTextFormat(Qt::PlainText);
    refreshTheme();
}

void EmptyNote::refreshTheme()
{
    const Palette p = currentPalette();
    const int horizontal = m_standalone ? Metrics::paneGutter + Spacing::control : Spacing::control;
    const int vertical = m_standalone ? Metrics::paneGutter : Spacing::control;
    setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; padding: %3px %4px;")
                      .arg(p.secondary.name())
                      .arg(Typography::body)
                      .arg(vertical)
                      .arg(horizontal));
}

// ---------------------------------------------------------------- Hairline

Hairline::Hairline(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(1);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Hairline::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.fillRect(rect(), currentPalette().line);
}

// ---------------------------------------------------------------- ElidedLabel

ElidedLabel::ElidedLabel(QWidget *parent) : QLabel(parent)
{
    setTextFormat(Qt::PlainText);
}

void ElidedLabel::setFullText(const QString &text)
{
    setTextFormat(Qt::PlainText);
    m_full = text;
    QLabel::setText(text);
    updateGeometry();
    updateElided();
}

void ElidedLabel::setElideMode(Qt::TextElideMode mode)
{
    m_mode = mode;
    updateElided();
}

void ElidedLabel::setRichText(const QString &html)
{
    m_full.clear(); // rich text bypasses elision
    setTextFormat(Qt::RichText);
    QLabel::setText(html);
    updateGeometry();
}

QSize ElidedLabel::sizeHint() const
{
    if (m_full.isEmpty())
        return QLabel::sizeHint();
    // Stable width hint from the FULL text so elision never feeds back into
    // a narrower width, while taking height from QLabel::sizeHint() so
    // widget-local QSS font-size rules are always honoured without clipping.
    const QFontMetricsF fm(font());
    const QMargins m = contentsMargins();
    const int h = qMax(QLabel::sizeHint().height(),
                       qCeil(fm.height()) + m.top() + m.bottom() + 2);
    return QSize(qCeil(fm.horizontalAdvance(m_full)) + m.left() + m.right() + 2, h);
}

QSize ElidedLabel::minimumSizeHint() const
{
    return QSize(0, sizeHint().height());
}

void ElidedLabel::resizeEvent(QResizeEvent *event)
{
    QLabel::resizeEvent(event);
    updateElided();
}

void ElidedLabel::changeEvent(QEvent *event)
{
    QLabel::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateGeometry();
        updateElided();
    }
}

void ElidedLabel::updateElided()
{
    if (m_full.isEmpty())
        return;
    const int width = contentsRect().width();
    if (width <= 0)
        return;
    const QString elided = fontMetrics().elidedText(m_full, m_mode, width);
    if (elided != text())
        QLabel::setText(elided);
}

// ---------------------------------------------------------------- FlowLayout

FlowLayout::FlowLayout(int margin, int hSpacing, int vSpacing)
    : QLayout(), m_hSpace(hSpacing), m_vSpace(vSpacing)
{
    setContentsMargins(margin, margin, margin, margin);
}

FlowLayout::~FlowLayout()
{
    QLayoutItem *item;
    while ((item = takeAt(0)))
        delete item;
}

void FlowLayout::addItem(QLayoutItem *item)
{
    m_items.append(item);
}

int FlowLayout::count() const
{
    return m_items.size();
}

QLayoutItem *FlowLayout::itemAt(int index) const
{
    return m_items.value(index);
}

QLayoutItem *FlowLayout::takeAt(int index)
{
    return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr;
}

QSize FlowLayout::sizeHint() const
{
    return minimumSize();
}

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (const QLayoutItem *item : m_items)
        size = size.expandedTo(item->minimumSize());
    const QMargins margins = contentsMargins();
    size += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    return size;
}

void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

Qt::Orientations FlowLayout::expandingDirections() const
{
    return Qt::Horizontal | Qt::Vertical;
}

bool FlowLayout::hasHeightForWidth() const
{
    return true;
}

int FlowLayout::heightForWidth(int width) const
{
    return doLayout(QRect(0, 0, width, 0), true);
}

int FlowLayout::doLayout(const QRect &rect, bool testOnly) const
{
    const QRect area = rect.marginsRemoved(contentsMargins());
    int y = area.y();
    int rowWidth = 0, rowHeight = 0;
    QList<std::pair<QLayoutItem *, QSize>> row;
    const auto placeRow = [&] {
        int x = alignment() & Qt::AlignRight ? area.right() + 1 - rowWidth : area.x();
        for (const auto &[item, size] : std::as_const(row)) {
            if (!testOnly)
                item->setGeometry(QRect(QPoint(x, y), size));
            x += size.width() + m_hSpace;
        }
        row.clear();
    };
    for (QLayoutItem *item : m_items) {
        if (item->isEmpty())
            continue;
        // Honor explicit minimum sizes (option chips set a minimum width);
        // a bare sizeHint can be narrower and would clip the label.
        const QSize size = item->sizeHint().expandedTo(item->minimumSize());
        if (!row.isEmpty() && rowWidth + m_hSpace + size.width() > area.width()) {
            placeRow();
            y += rowHeight + m_vSpace;
            rowWidth = rowHeight = 0;
        }
        rowWidth += (row.isEmpty() ? 0 : m_hSpace) + size.width();
        rowHeight = qMax(rowHeight, size.height());
        row.append({item, size});
    }
    placeRow();
    return y + rowHeight - rect.y() + contentsMargins().bottom();
}

// ---------------------------------------------------------------- SecondaryButton

SecondaryButton::SecondaryButton(const QString &text, QWidget *parent) : QPushButton(text, parent)
{
    setCursor(Qt::PointingHandCursor);
    refreshTheme();
}

void SecondaryButton::refreshTheme()
{
    const Palette p = currentPalette();
    setStyleSheet(QStringLiteral(
                      "QPushButton { color: %1; background-color: %2; border: 1px solid %3;"
                      " border-radius: %4px; padding: 0px 12px; min-height: 30px;"
                      " font-size: %8pt; font-weight: 500; }"
                      "QPushButton:hover { border-color: %5; }"
                      "QPushButton:pressed { background-color: %6; }"
                      "QPushButton:disabled { color: %7; border-color: %3; }")
                      .arg(p.ink.name(), p.page.name(), p.line.name())
                      .arg(Metrics::controlRadius)
                      .arg(p.lineStrong.name(), p.fill.name(), p.tertiary.name())
                      .arg(Typography::body));
}

void SecondaryButton::setLeadingIcon(const QString &iconName)
{
    // Room after the glyph is part of the icon: the button's own gap is too
    // tight and has no property.
    const qreal ratio = devicePixelRatioF();
    const QSize size(Metrics::compactIcon + Spacing::detail, Metrics::compactIcon);
    QPixmap padded(size * ratio);
    padded.setDevicePixelRatio(ratio);
    padded.fill(Qt::transparent);
    QPainter painter(&padded);
    Studio::paintIcon(painter, {}, iconName, currentPalette().secondary, Metrics::compactIcon);
    painter.end();
    setIcon(padded);
    setIconSize(size);
}

void Studio::showHiddenFilesIfWanted(QFileDialog &dialog)
{
    if (AppPreferences::hiddenFilesInDialogs.isOn())
        dialog.setFilter(dialog.filter() | QDir::Hidden);
}
