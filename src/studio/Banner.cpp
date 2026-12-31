#include "Banner.h"

#include "StudioPaneComponents.h"

#include <QHBoxLayout>
#include <QPainter>

namespace Studio {

namespace {
constexpr int kHeight = 44;
}

Banner::Banner(const QString &iconName, const QString &action, ActionButton::Kind kind,
               const QString &actionIcon, QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(kHeight);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(Metrics::paneHeaderLeading, Spacing::detail, Metrics::paneGutter, Spacing::detail + 1);
    row->setSpacing(Spacing::group);
    if (iconName.isEmpty())
        row->addWidget(new Spinner);
    else
        row->addWidget(new IconView(iconName, &Palette::accent));
    m_text = new Text({});
    m_text->setWordWrap(true);
    m_text->setMinimumWidth(1); // wraps rather than widening the window
    row->addWidget(m_text, 1);
    auto *button = new ActionButton(action, kind, actionIcon);
    button->setCompact(true);
    connect(button, &QAbstractButton::clicked, this, &Banner::actionRequested);
    row->addWidget(button);
}

void Banner::setText(const QString &text)
{
    m_text->setText(text);
    setAccessibleName(text);
}

void Banner::setDismissible(const QString &help)
{
    auto *close = new IconButton(QStringLiteral("close"), help, nullptr, Metrics::compactSize, 12);
    connect(close, &QAbstractButton::clicked, this, &Banner::dismissed);
    layout()->addWidget(close);
}

void Banner::paintEvent(QPaintEvent *)
{
    const Palette colors = currentPalette();
    QPainter p(this);
    p.fillRect(rect(), colors.chrome);
    p.fillRect(0, height() - 1, width(), 1, colors.line);
}

} // namespace Studio
