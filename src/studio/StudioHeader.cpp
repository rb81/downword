#include "StudioHeader.h"
#include "StudioTheme.h"
#include "StudioIcons.h"

#include <QAbstractButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>

// Part of the breadcrumb: a name, optionally with an icon before it and a
// quieter extension after it.
class CrumbButton : public QAbstractButton
{
public:
    CrumbButton(const QString &iconName, qreal size, int weight, QWidget *parent)
        : QAbstractButton(parent), m_icon(iconName), m_size(size), m_weight(weight)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    void setName(const QString &name, const QString &suffix = {})
    {
        setText(name);
        m_suffix = suffix;
        setAccessibleName(name + suffix);
        updateGeometry();
        update();
    }

    void setDimmed(bool dimmed)
    {
        m_dimmed = dimmed;
        update();
    }

    QSize sizeHint() const override
    {
        return {fixedWidth() + QFontMetrics(nameFont()).horizontalAdvance(text()) + 1, kHeight};
    }
    QSize minimumSizeHint() const override { return {fixedWidth() + 24, kHeight}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Studio::Palette p = Studio::currentPalette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (isEnabled() && (underMouse() || isDown() || hasFocus())) {
            painter.setPen(hasFocus() ? QPen(p.accent) : Qt::NoPen);
            painter.setBrush(isDown() ? p.fill : p.hover);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), Studio::Metrics::controlRadius,
                                    Studio::Metrics::controlRadius);
        }
        int x = kPadding;
        if (!m_icon.isEmpty()) {
            Studio::paintIcon(painter, QPointF(x, (height() - kGlyph) / 2), m_icon, m_dimmed ? p.tertiary : p.accent, kGlyph);
            x += kGlyph + kGap;
        }
        const bool secondary = !m_icon.isEmpty();
        painter.setFont(nameFont());
        painter.setPen(m_dimmed ? p.tertiary : secondary ? p.secondary : p.ink);
        const QString shown = painter.fontMetrics().elidedText(text(), Qt::ElideMiddle, width() - fixedWidth());
        painter.drawText(QRect(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
        if (!m_suffix.isEmpty()) {
            x += painter.fontMetrics().horizontalAdvance(shown) + kGap;
            painter.setFont(Studio::Typography::ui(Studio::Typography::small));
            painter.setPen(p.tertiary);
            painter.drawText(QRect(x, 1, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, m_suffix);
        }
    }

private:
    static constexpr int kHeight = 28;
    static constexpr int kPadding = 6;
    static constexpr int kGlyph = 14;
    static constexpr int kGap = 4;

    QFont nameFont() const { return Studio::Typography::ui(m_size, m_weight); }
    int fixedWidth() const
    {
        int width = 2 * kPadding + (m_icon.isEmpty() ? 0 : kGlyph + kGap);
        if (!m_suffix.isEmpty())
            width += kGap + QFontMetrics(Studio::Typography::ui(Studio::Typography::small)).horizontalAdvance(m_suffix);
        return width;
    }

    QString m_icon;
    QString m_suffix;
    qreal m_size;
    int m_weight;
    bool m_dimmed = false;
};

StudioHeader::StudioHeader(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(Studio::Metrics::headerHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioHeader { background-color: %1; border-bottom: 1px solid %2; }")
                      .arg(p.chrome.name(), p.line.name()));
    setAttribute(Qt::WA_StyledBackground, true);

    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(Studio::Metrics::headerGutter - 6, 0, // the crumbs pad their own text
                                  Studio::Metrics::headerGutter, 0);
    m_layout->setSpacing(0);

    // ---- Left: document identity ----
    auto *identity = new QHBoxLayout;
    identity->setSpacing(0);
    identity->setContentsMargins(0, 0, 0, 0);

    m_folderButton = new CrumbButton(QStringLiteral("folder"), Studio::Typography::body, QFont::Normal, this);
    m_folderButton->setObjectName(QStringLiteral("studioHeaderFolder"));
    m_folderButton->setToolTip(tr("Browse folder in Workspace"));
    m_folderButton->hide();

    m_separator = new QLabel(QStringLiteral("/"), this);
    m_separator->setObjectName(QStringLiteral("studioHeaderSeparator"));
    m_separator->hide();

    m_titleButton = new CrumbButton({}, Studio::Typography::paneTitle, QFont::DemiBold, this);
    m_titleButton->setObjectName(QStringLiteral("studioHeaderTitle"));

    m_editedDot = new QLabel(QStringLiteral("●"), this);
    m_editedDot->setStyleSheet(QStringLiteral("color: %1; font-size: 8pt;")
                                   .arg(p.accent.name()));
    m_editedDot->hide();

    identity->addWidget(m_folderButton);
    identity->addWidget(m_separator);
    identity->addWidget(m_titleButton);
    identity->addWidget(m_editedDot);
    identity->addStretch();

    m_layout->addLayout(identity, 1);

    // ---- Right: actions ----
    auto *actions = new QHBoxLayout;
    actions->setSpacing(4);
    actions->setContentsMargins(0, 0, 0, 0);

    m_saveButton = new QToolButton(this);
    m_saveButton->setIcon(Studio::icon(QStringLiteral("save"), p.secondary, Studio::Metrics::actionIcon));
    m_saveButton->setToolTip(tr("Save"));
    m_saveButton->setAccessibleName(tr("Save"));
    m_saveButton->setIconSize(QSize(Studio::Metrics::actionIcon, Studio::Metrics::actionIcon));
    m_saveButton->setCursor(Qt::PointingHandCursor);
    m_saveButton->setEnabled(false);

    m_focusButton = new QToolButton(this);
    m_focusButton->setIcon(Studio::icon(QStringLiteral("focus"), p.secondary, Studio::Metrics::actionIcon));
    m_focusButton->setToolTip(tr("Focus Mode"));
    m_focusButton->setAccessibleName(tr("Focus Mode"));
    m_focusButton->setIconSize(QSize(Studio::Metrics::actionIcon, Studio::Metrics::actionIcon));
    m_focusButton->setCheckable(true);
    m_focusButton->setCursor(Qt::PointingHandCursor);

    m_exportButton = new QToolButton(this);
    m_exportButton->setIcon(Studio::icon(QStringLiteral("export"), p.secondary, Studio::Metrics::actionIcon));
    m_exportButton->setToolTip(tr("Export"));
    m_exportButton->setAccessibleName(tr("Export"));
    m_exportButton->setIconSize(QSize(Studio::Metrics::actionIcon, Studio::Metrics::actionIcon));
    m_exportButton->setCursor(Qt::PointingHandCursor);

    actions->addWidget(m_saveButton);
    actions->addWidget(m_focusButton);
    actions->addWidget(m_exportButton);
    m_layout->addLayout(actions);

    connect(m_folderButton, &QAbstractButton::clicked, this, &StudioHeader::folderClicked);
    connect(m_titleButton, &QAbstractButton::clicked, this, &StudioHeader::renameRequested);
    connect(m_saveButton, &QToolButton::clicked, this, &StudioHeader::saveRequested);
    connect(m_focusButton, &QToolButton::clicked, this, [this](bool checked) {
        setFocusMode(checked);
        emit focusModeRequested();
    });
    connect(m_exportButton, &QToolButton::clicked, this, &StudioHeader::exportRequested);
}

void StudioHeader::setDocumentIdentity(const QString &folderName, const QString &title,
                                        const QString &fileExtension, bool isEdited)
{
    const bool hasFolder = !folderName.isEmpty();
    m_folderButton->setVisible(hasFolder);
    m_separator->setVisible(hasFolder);
    if (hasFolder)
        m_folderButton->setName(folderName);

    m_titleButton->setName(title, fileExtension.isEmpty() ? QString() : QLatin1Char('.') + fileExtension);
    m_titleButton->setToolTip(hasFolder ? tr("Rename document…") : tr("Save document…"));
    m_editedDot->setVisible(isEdited);
}

void StudioHeader::setFocusMode(bool active)
{
    m_focusMode = active;
    m_focusButton->setChecked(active);
    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioHeader { background-color: %1; border-bottom-color: %2; }")
                      .arg(active ? p.canvas.name() : p.chrome.name(),
                           active ? p.canvas.name() : p.line.name()));
    m_folderButton->setDimmed(active);
    m_titleButton->setDimmed(active);
    m_separator->setStyleSheet(QStringLiteral("color: %1;").arg(p.tertiary.name()));
}

void StudioHeader::setRenamable(bool renamable)
{
    m_titleButton->setEnabled(renamable);
}

void StudioHeader::setSaveEnabled(bool enabled)
{
    m_saveButton->setEnabled(enabled);
    m_saveButton->setToolTip(enabled ? tr("Save") : tr("Document is saved"));
    const Studio::Palette p = Studio::currentPalette();
    m_saveButton->setIcon(Studio::icon(QStringLiteral("save"),
                                        enabled ? p.ink : p.tertiary,
                                        Studio::Metrics::actionIcon));
}

QWidget *StudioHeader::titleWidget() const
{
    return m_titleButton;
}

void StudioHeader::refreshTheme()
{
    const Studio::Palette p = Studio::currentPalette();
    m_editedDot->setStyleSheet(QStringLiteral("color: %1; font-size: 8pt;").arg(p.accent.name()));
    m_focusButton->setIcon(Studio::icon(QStringLiteral("focus"), p.secondary, Studio::Metrics::actionIcon));
    m_exportButton->setIcon(Studio::icon(QStringLiteral("export"), p.secondary, Studio::Metrics::actionIcon));
    setSaveEnabled(m_saveButton->isEnabled());
    setFocusMode(m_focusMode);
}
