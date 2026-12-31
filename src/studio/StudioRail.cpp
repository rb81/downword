#include "StudioRail.h"
#include "StudioTheme.h"
#include "StudioIcons.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

StudioRail::StudioRail(QWidget *parent)
    : QWidget(parent), m_group(new QButtonGroup(this)), m_layout(new QVBoxLayout(this))
{
    setFixedWidth(Studio::Metrics::railWidth);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_layout->setContentsMargins(0, 12, 0, 14);
    m_layout->setSpacing(9);
    m_layout->addStretch();
    m_group->setExclusive(false);

    // Set the dark rail background directly (QSS class selectors can be unreliable).
    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioRail { background-color: %1; border: none; }")
                      .arg(p.rail.name()));
    setAttribute(Qt::WA_StyledBackground, true);
}

QToolButton *StudioRail::makeButton(const QString &label, const QString &iconName, int iconSize)
{
    auto *button = new QToolButton(this);
    button->setIcon(Studio::railIcon(iconName, iconSize));
    button->setToolTip(label);
    button->setAccessibleName(label.section(QStringLiteral(" ("), 0, 0)); // without the shortcut
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setIconSize(QSize(iconSize, iconSize));
    button->setFixedSize(Studio::Metrics::railButton, Studio::Metrics::railButton);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

int StudioRail::addPane(const QString &label, const QString &iconName)
{
    const int index = m_group->buttons().size();
    QToolButton *button = makeButton(label, iconName, Studio::Metrics::railIcon);
    m_group->addButton(button, index);
    m_layout->insertWidget(m_layout->count() - 1, button, 0, Qt::AlignHCenter);

    connect(button, &QToolButton::clicked, this, [this, index] {
        const int next = index != m_activePane || m_preferencesOpen ? index : -1;
        if (!m_preferencesOpen) // unsaved settings may still keep them open
            m_activePane = next;
        updateButtons();
        emit paneSelected(next);
    });
    button->setProperty("iconName", iconName);
    return index;
}

void StudioRail::addDivider(int index)
{
    m_dividedPane = index;
    m_divider = new QWidget(this);
    m_divider->setFixedSize(22, 19);
    m_layout->insertWidget(m_layout->count() - 1, m_divider, 0, Qt::AlignHCenter);
}

void StudioRail::addPreferences(const QString &label, const QString &iconName)
{
    m_preferencesButton = makeButton(label, iconName, Studio::Metrics::railIcon);
    m_preferencesButton->setProperty("iconName", iconName);
    m_layout->addWidget(m_preferencesButton, 0, Qt::AlignHCenter);
    connect(m_preferencesButton, &QToolButton::clicked, this, [this] {
        updateButtons();
        emit preferencesRequested();
    });
}

void StudioRail::setActivePane(int index)
{
    m_activePane = index;
    updateButtons();
}

void StudioRail::setPreferencesOpen(bool open)
{
    m_preferencesOpen = open;
    updateButtons();
}

void StudioRail::setPaneAvailable(int index, bool available)
{
    m_group->button(index)->setVisible(available);
    if (m_divider && index == m_dividedPane)
        m_divider->setVisible(available);
}

void StudioRail::updateButtons()
{
    const Studio::Palette p = Studio::currentPalette();
    const auto style = [&p](QToolButton *button, bool active) {
        button->setChecked(active);
        button->setIcon(Studio::icon(button->property("iconName").toString(),
                                     active ? p.railActive : p.railInk, Studio::Metrics::railIcon));
    };
    for (QAbstractButton *button : m_group->buttons())
        style(static_cast<QToolButton *>(button), !m_preferencesOpen && m_group->id(button) == m_activePane);
    if (m_preferencesButton)
        style(m_preferencesButton, m_preferencesOpen);
    update();
}

void StudioRail::refreshTheme()
{
    setStyleSheet(QStringLiteral("StudioRail { background-color: %1; border: none; }")
                      .arg(Studio::currentPalette().rail.name()));
    updateButtons();
}

void StudioRail::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    if (m_divider && !m_divider->isHidden()) {
        QColor line = Studio::currentPalette().railInk;
        line.setAlphaF(0.25);
        QPainter(this).fillRect(QRect(m_divider->x(), m_divider->geometry().center().y(), m_divider->width(), 1), line);
    }
    const QAbstractButton *active = m_preferencesOpen ? m_preferencesButton : m_group->button(m_activePane);
    if (!active || active->isHidden())
        return;

    const Studio::Palette p = Studio::currentPalette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const int barWidth = 3;
    const int barHeight = Studio::Metrics::railIndicatorHeight;
    const int x = 0;
    const int y = active->y() + (active->height() - barHeight) / 2;
    painter.fillRect(x, y, barWidth, barHeight, p.railActive);
}
