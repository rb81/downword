#include "IdentityHeader.h"

#include "studio/StudioIcons.h"
#include "studio/StudioPaneComponents.h"
#include "studio/StudioTheme.h"

#include <QKeyEvent>
#include <QPainter>

using namespace Studio;

IdentityHeader::IdentityHeader(const QString &iconName, QWidget *parent)
    : QAbstractButton(parent), m_iconName(iconName)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    // The chevron stands under the pane's close button.
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(Spacing::control, Spacing::control, 10, Spacing::control);
    layout->setSpacing(10);

    m_icon = new QLabel(this);
    m_icon->setFixedSize(Metrics::actionIcon, Metrics::actionIcon);
    layout->addWidget(m_icon);

    auto *text = new QVBoxLayout;
    text->setSpacing(Spacing::detail);
    auto *title = new QHBoxLayout;
    title->setSpacing(0);
    m_name = new ElidedLabel(this);
    m_name->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    title->addWidget(m_name);
    m_suffix = new QLabel(this);
    m_suffix->setTextFormat(Qt::PlainText);
    title->addWidget(m_suffix);
    title->addStretch(1);
    text->addLayout(title);
    m_place = new ElidedLabel(this);
    text->addWidget(m_place);
    layout->addLayout(text, 1);

    m_chevron = new QLabel(this);
    m_chevron->setFixedSize(Metrics::compactIcon, Metrics::compactIcon);
    layout->addWidget(m_chevron);
    for (QLabel *label : findChildren<QLabel *>())
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
    refreshTheme();
}

void IdentityHeader::setIdentity(const QString &name, const QString &suffix, const QString &place, const QString &help)
{
    m_name->setFullText(name);
    m_suffix->setText(suffix);
    m_suffix->setVisible(!suffix.isEmpty());
    m_place->setFullText(place);
    setToolTip(help);
    setAccessibleName(name + suffix);
    setAccessibleDescription(place);
}

QString IdentityHeader::name() const
{
    return m_name->fullText();
}

QString IdentityHeader::place() const
{
    return m_place->fullText();
}

void IdentityHeader::refreshTheme()
{
    const Palette p = currentPalette();
    m_icon->setPicture(Studio::picture(m_iconName, p.accent, Metrics::actionIcon));
    m_chevron->setPicture(Studio::picture(QStringLiteral("chevron"), p.secondary, Metrics::compactIcon));
    const QString style = QStringLiteral("color: %1; font-size: %2pt; font-weight: %3;");
    m_name->setStyleSheet(style.arg(p.ink.name()).arg(Typography::rowTitle).arg(500));
    m_suffix->setStyleSheet(style.arg(p.tertiary.name()).arg(Typography::rowTitle).arg(500));
    m_place->setStyleSheet(style.arg(p.secondary.name()).arg(Typography::small).arg(400));
    update();
}

QSize IdentityHeader::sizeHint() const
{
    return layout()->sizeHint();
}

void IdentityHeader::paintEvent(QPaintEvent *)
{
    const Palette p = currentPalette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (underMouse()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.hover);
        painter.drawRoundedRect(QRectF(rect()), Metrics::rowRadius, Metrics::rowRadius);
    }
    if (hasFocus()) {
        painter.setPen(QPen(p.accent, 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), Metrics::rowRadius, Metrics::rowRadius);
    }
}

void IdentityHeader::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Down)
        click();
    else
        QAbstractButton::keyPressEvent(event);
}
