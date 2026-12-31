#include "StudioStatusBar.h"
#include "PreferencesControls.h"
#include "StudioTheme.h"
#include "StudioIcons.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QTextEdit>
#include <QToolButton>

StudioStatusBar::StudioStatusBar(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(Studio::Metrics::statusHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioStatusBar { background-color: %1; border-top: 1px solid %2; }")
                      .arg(p.chrome.name(), p.line.name()));
    setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(20, 0, 20, 0);
    layout->setSpacing(6);

    // ---- Left: statistics ----
    m_words = new QLabel(this);
    m_words->setObjectName(QStringLiteral("studioStatusWords"));
    m_words->setCursor(Qt::PointingHandCursor);
    m_words->setToolTip(tr("Show document statistics"));

    auto *sep1 = new QLabel(QStringLiteral("·"), this);
    m_characters = new QLabel(this);
    auto *sep2 = new QLabel(QStringLiteral("·"), this);
    m_readingTime = new QLabel(this);

    layout->addWidget(m_words);
    layout->addWidget(sep1);
    layout->addWidget(m_characters);
    layout->addWidget(sep2);
    layout->addWidget(m_readingTime);
    m_problem = new QWidget(this);
    auto *problem = new QHBoxLayout(m_problem);
    problem->setContentsMargins(0, 0, 0, 0);
    problem->setSpacing(6);
    problem->addWidget(new QLabel(QStringLiteral("·")));
    problem->addWidget(new Studio::IconView(QStringLiteral("alert-triangle"), &Studio::Palette::warning));
    m_problemTitle = new QLabel;
    problem->addWidget(m_problemTitle);
    m_problem->hide();
    layout->addWidget(m_problem);
    m_imagesLoading = new QLabel(tr("·  Loading images…"));
    m_imagesLoading->setObjectName(QStringLiteral("imagesLoading"));
    m_imagesLoading->hide();
    layout->addWidget(m_imagesLoading);
    m_imagesFailed = new QToolButton;
    m_imagesFailed->setObjectName(QStringLiteral("imagesFailed"));
    m_imagesFailed->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_imagesFailed->setCursor(Qt::PointingHandCursor);
    m_imagesFailed->setIcon(Studio::icon(QStringLiteral("alert-triangle"), p.warning, 14));
    m_imagesFailed->setIconSize(QSize(14, 14));
    m_imagesFailed->setToolTip(tr("Try to load them again"));
    m_imagesFailed->hide();
    connect(m_imagesFailed, &QToolButton::clicked, this, &StudioStatusBar::imageRetryRequested);
    layout->addWidget(m_imagesFailed);
    layout->addStretch();

    // ---- Right: mode toggle + zoom ----
    m_modeToggle = new QToolButton(this);
    m_modeToggle->setText(tr("Markdown"));
    m_modeToggle->setToolTip(tr("Show raw Markdown source"));
    m_modeToggle->setCursor(Qt::PointingHandCursor);

    auto *sep3 = new QFrame(this);
    sep3->setFixedHeight(Studio::Metrics::compactSize);
    sep3->setProperty("studioHairline", QStringLiteral("vertical"));

    m_zoomOut = new QToolButton(this);
    m_zoomOut->setObjectName(QStringLiteral("studioZoomButton"));
    m_zoomOut->setIcon(Studio::icon(QStringLiteral("zoom-out"), p.secondary, Studio::Metrics::toolIcon));
    m_zoomOut->setToolTip(tr("Zoom Out"));
    m_zoomOut->setIconSize(QSize(Studio::Metrics::toolIcon, Studio::Metrics::toolIcon));
    m_zoomOut->setFixedSize(Studio::Metrics::compactSize, Studio::Metrics::compactSize);
    m_zoomOut->setFocusPolicy(Qt::NoFocus);
    m_zoomOut->setCursor(Qt::PointingHandCursor);

    m_zoomLabel = new QLabel(QStringLiteral("100%"), this);
    m_zoomLabel->setMinimumWidth(40);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    m_zoomLabel->setCursor(Qt::PointingHandCursor);

    m_zoomIn = new QToolButton(this);
    m_zoomIn->setObjectName(QStringLiteral("studioZoomButton"));
    m_zoomIn->setIcon(Studio::icon(QStringLiteral("zoom-in"), p.secondary, Studio::Metrics::toolIcon));
    m_zoomIn->setToolTip(tr("Zoom In"));
    m_zoomIn->setIconSize(QSize(Studio::Metrics::toolIcon, Studio::Metrics::toolIcon));
    m_zoomIn->setFixedSize(Studio::Metrics::compactSize, Studio::Metrics::compactSize);
    m_zoomIn->setFocusPolicy(Qt::NoFocus);
    m_zoomIn->setCursor(Qt::PointingHandCursor);

    layout->addWidget(m_modeToggle);
    layout->addWidget(sep3);
    layout->addWidget(m_zoomOut);
    layout->addWidget(m_zoomLabel);
    layout->addWidget(m_zoomIn);

    m_zoomLabel->setToolTip(tr("Zoom level"));
    m_zoomLabel->installEventFilter(this);
    m_words->installEventFilter(this);

    connect(m_modeToggle, &QToolButton::clicked, this, [this] {
        m_sourceMode = !m_sourceMode;
        setSourceMode(m_sourceMode);
        emit sourceModeToggled();
    });
    connect(m_zoomOut, &QToolButton::clicked, this, &StudioStatusBar::zoomOutRequested);
    connect(m_zoomIn, &QToolButton::clicked, this, &StudioStatusBar::zoomInRequested);

    refreshStatistics();
}

void StudioStatusBar::setEditor(QTextEdit *editor)
{
    if (m_editor)
        disconnect(m_editor, nullptr, this, nullptr);
    m_editor = editor;
    if (m_editor) {
        // Widget-level textChanged follows setDocument swaps (source mode),
        // unlike a connection bound to one QTextDocument.
        connect(m_editor, &QTextEdit::textChanged,
                this, &StudioStatusBar::refreshStatistics);
    }
    refreshStatistics();
}

void StudioStatusBar::refreshStatistics()
{
    const auto statistics = m_editor ? DocumentStatistics::of(m_editor->toPlainText()) : DocumentStatistics();
    const auto [words, characters] = statistics;
    m_words->setText(words == 1 ? tr("1 word") : tr("%1 words").arg(words));
    m_characters->setText(characters == 1 ? tr("1 character") : tr("%1 characters").arg(characters));
    m_readingTime->setText(tr("%1 min read").arg(statistics.readingMinutes()));
    emit statisticsChanged(statistics);
}

void StudioStatusBar::setZoom(qreal zoom, bool fitWidth)
{
    m_zoom = zoom;
    m_fitWidth = fitWidth;
    m_zoomLabel->setText(tr("%1%").arg(qRound(zoom * 100)));
    m_zoomOut->setEnabled(zoom > 0.501);
    m_zoomIn->setEnabled(zoom < 2.999);
}

void StudioStatusBar::setFocusMode(bool active)
{
    setProperty("focusMode", active);
    const Studio::Palette p = Studio::currentPalette();
    setStyleSheet(QStringLiteral("StudioStatusBar { background-color: %1; border-top: 1px solid %2; }")
                      .arg(active ? p.canvas.name() : p.chrome.name(),
                           active ? p.canvas.name() : p.line.name()));
}

void StudioStatusBar::setProblem(const QString &title, const QString &detail)
{
    m_problemTitle->setText(title);
    m_problem->setToolTip(detail);
    m_problem->setVisible(!title.isEmpty());
}

void StudioStatusBar::setImages(int loading, int failed)
{
    m_imagesLoading->setVisible(loading > 0);
    m_imagesFailed->setText(failed == 1 ? tr("1 image didn’t load") : tr("%1 images didn’t load").arg(failed));
    m_imagesFailed->setVisible(failed > 0);
}

void StudioStatusBar::refreshTheme()
{
    const Studio::Palette p = Studio::currentPalette();
    m_imagesFailed->setIcon(Studio::icon(QStringLiteral("alert-triangle"), p.warning, 14));
    m_zoomOut->setIcon(Studio::icon(QStringLiteral("zoom-out"), p.secondary, Studio::Metrics::toolIcon));
    m_zoomIn->setIcon(Studio::icon(QStringLiteral("zoom-in"), p.secondary, Studio::Metrics::toolIcon));
    setFocusMode(property("focusMode").toBool());
    update();
}

bool StudioStatusBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_words && event->type() == QEvent::MouseButtonRelease) {
        emit statisticsClicked();
        return true;
    }
    if (watched != m_zoomLabel || event->type() != QEvent::MouseButtonRelease)
        return QWidget::eventFilter(watched, event);
    QMenu menu(this);
    QAction *fit = menu.addAction(tr("Fit Width"), this, &StudioStatusBar::zoomFitRequested);
    fit->setCheckable(true);
    fit->setChecked(m_fitWidth);
    menu.addSeparator();
    for (int percent : {75, 90, 100, 110, 125, 150, 200}) {
        QAction *level = menu.addAction(tr("%1%").arg(percent), this, [this, percent] {
            emit zoomLevelRequested(percent / 100.0);
        });
        level->setCheckable(true);
        level->setChecked(!m_fitWidth && qRound(m_zoom * 100) == percent);
    }
    menu.exec(m_zoomLabel->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
    return true;
}

void StudioStatusBar::setSourceMode(bool active)
{
    m_sourceMode = active;
    m_modeToggle->setText(active ? tr("Document") : tr("Markdown"));
    m_modeToggle->setToolTip(active ? tr("Show rendered document") : tr("Show raw Markdown source"));
}
