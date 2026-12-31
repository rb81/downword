#include "ContentsPane.h"

#include "DocumentTab.h"
#include "studio/PreferencesControls.h"
#include "studio/StudioTheme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QTextCursor>
#include <QVBoxLayout>

using namespace Studio;

ContentsPane::ContentsPane(QWidget *parent)
    : StudioPane(tr("Contents"), parent)
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
                              "QScrollArea { background: transparent; border: none; }"
                              "QScrollArea > QWidget > QWidget { background: transparent; }"));
    contentLayout()->addWidget(scroll, 1);

    auto *content = new QWidget;
    m_stack = new QVBoxLayout(content);
    m_stack->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter,
                                Metrics::paneGutter);
    m_stack->setSpacing(0);

    // Document card: title, section count, then the rule a region inset
    // from the text above and the rows below (macOS documentCard).
    auto *card = new QWidget(content);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(Spacing::control, 0, Spacing::control, Metrics::paneGutter);
    cardLayout->setSpacing(Spacing::detail);

    const Palette p = currentPalette();
    m_cardTitle = new QLabel(card);
    m_cardTitle->setStyleSheet(QStringLiteral("color: %1; font-size: 15pt; font-weight: 600;")
                                   .arg(p.ink.name()));
    m_cardTitle->setWordWrap(true);
    m_cardTitle->setTextFormat(Qt::PlainText);
    m_cardTitle->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    cardLayout->addWidget(m_cardTitle);

    m_cardCount = new QLabel(card);
    m_cardCount->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                   .arg(p.secondary.name())
                                   .arg(Typography::small));
    cardLayout->addWidget(m_cardCount);

    m_stack->addWidget(card);
    m_stack->addWidget(new Hairline(content));
    m_stack->addSpacing(Metrics::paneGutter);

    m_rowsHolder = new QWidget(content);
    m_stack->addWidget(m_rowsHolder);
    m_stack->addStretch(1);

    scroll->setWidget(content);

    m_rebuildTimer.setSingleShot(true);
    m_rebuildTimer.setInterval(180); // macOS debounce for contentDidChange
    connect(&m_rebuildTimer, &QTimer::timeout, this, &ContentsPane::rebuild);

    m_currentTimer.setSingleShot(true);
    m_currentTimer.setInterval(150); // macOS debounce for caret moves
    connect(&m_currentTimer, &QTimer::timeout, this, &ContentsPane::updateCurrentSection);

    rebuild();
}

void ContentsPane::setDocument(DocumentTab *tab)
{
    if (m_tab == tab) {
        for (int i = 0; i < m_rows.size() && i < m_items.size(); ++i)
            if (m_rows[i]->isSelected()) {
                m_rows[i]->setControls(moveControls(m_items[i]));
                break;
            }
        return;
    }
    m_rebuildTimer.stop();
    m_currentTimer.stop();
    if (m_tab) {
        disconnect(m_tab, &QTextEdit::textChanged, this, nullptr);
        disconnect(m_tab, &QTextEdit::cursorPositionChanged, this, nullptr);
    }
    m_tab = tab;
    if (m_tab) {
        // Widget-level textChanged follows source-mode document swaps.
        connect(m_tab, &QTextEdit::textChanged, this,
                &ContentsPane::scheduleRebuild);
        connect(m_tab, &QTextEdit::cursorPositionChanged, this,
                &ContentsPane::scheduleCurrentUpdate);
    }
    rebuild();
}

void ContentsPane::scheduleRebuild()
{
    m_rebuildTimer.start();
}

void ContentsPane::scheduleCurrentUpdate()
{
    m_currentTimer.start();
}

void ContentsPane::rebuild()
{
    const int holderIndex = m_stack->indexOf(m_rowsHolder);
    m_stack->removeWidget(m_rowsHolder);
    m_rowsHolder->hide();
    m_rowsHolder->deleteLater();
    m_rows.clear();

    m_rowsHolder = new QWidget;
    auto *rows = new QVBoxLayout(m_rowsHolder);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(Spacing::row);
    m_stack->insertWidget(holderIndex, m_rowsHolder);

    m_items = m_tab ? md::outline(m_tab->document()) : QList<md::OutlineItem>();

    m_cardTitle->setText(m_tab ? m_tab->title() : QString());
    m_cardCount->setText(m_items.size() == 1 ? tr("1 section")
                                              : tr("%1 sections").arg(m_items.size()));

    if (m_items.isEmpty()) {
        if (m_tab)
            rows->addWidget(new EmptyNote(
                tr("No headings yet. Add a heading from the ribbon to build a table of contents."),
                false, m_rowsHolder));
        m_currentId = -1;
        return;
    }

    // How the headings read as a contents list: a lone top-level heading is
    // the document's own title, so the sections beneath it are the numbered
    // entries.
    int minLevel = 6;
    for (const md::OutlineItem &item : std::as_const(m_items))
        minLevel = qMin(minLevel, item.level);
    int atMinimum = 0;
    int deeper = 0;
    for (const md::OutlineItem &item : std::as_const(m_items)) {
        if (item.level == minLevel)
            ++atMinimum;
        else if (deeper == 0 || item.level < deeper)
            deeper = item.level;
    }
    m_topLevel = (atMinimum == 1 && deeper > 0) ? deeper : minLevel;

    int count = 0;
    for (const md::OutlineItem &item : std::as_const(m_items)) {
        auto *row = new PaneRow(m_rowsHolder);
        row->setLeadingText(item.level == m_topLevel
                                ? QStringLiteral("%1").arg(++count, 2, 10, QLatin1Char('0'))
                                : QStringLiteral("H%1").arg(item.level));
        // setFont carries the monospace family; the size comes from the
        // widget-local QSS in styleRow (the app-wide QSS overrides setFont
        // sizes with its global QWidget rule).
        row->leadingLabel()->setFont(Typography::mono(Typography::small));
        row->leadingLabel()->setFixedWidth(Metrics::actionIcon);
        row->leadingLabel()->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        const QString title = item.isUntitled ? tr("Untitled section") : item.title;
        row->setTitleHtml(title.toHtmlEscaped());
        row->setAccessibleName(title);
        // At most two lines.
        row->titleLabel()->setWordWrap(true);
        row->titleLabel()->setMaximumHeight(
            2 * QFontMetricsF(Typography::ui(Typography::body)).lineSpacing() + 2);
        // Always there, so no row changes shape as the current one does.
        row->setControlsRoom(2 * Metrics::compactSize);
        row->setIndent(qBound(0, item.level - m_topLevel, 3) * 16);
        row->setMinimumHeight(Metrics::fieldHeight);
        styleRow(row, item, false);
        connect(row, &PaneRow::clicked, this, [this, item] { emit navigateRequested(item.headingPos); });
        rows->addWidget(row);
        m_rows.append(row);
    }

    m_rowsHolder->show(); // now, so that a row can take the focus
    m_currentId = -1;
    updateCurrentSection();
}

void ContentsPane::styleRow(PaneRow *row, const md::OutlineItem &item, bool current)
{
    const Palette p = currentPalette();
    const int depth = qMax(item.level - m_topLevel, 0);
    const bool isTitle = item.level < m_topLevel;
    const int weight = current || isTitle ? 600 : (depth == 0 ? 500 : 400);

    row->leadingLabel()->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                           .arg((current ? p.accent : p.tertiary).name())
                                           .arg(Typography::small));
    row->titleLabel()->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; font-weight: %3;")
                                         .arg((depth == 0 || current ? p.ink : p.secondary).name())
                                         .arg(Typography::body)
                                         .arg(weight));
    if (current != row->isSelected())
        row->setControls(current ? moveControls(item) : nullptr);
    row->setSelected(current);
}

QWidget *ContentsPane::moveControls(const md::OutlineItem &item)
{
    auto *controls = new QWidget;
    auto *layout = new QHBoxLayout(controls);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const auto add = [&](const QString &icon, const QString &help, const QString &name, bool up) {
        auto *button = new IconButton(icon, help, controls, Metrics::compactSize, Metrics::compactIcon);
        button->setObjectName(name);
        button->setEnabled(m_tab && !m_tab->isLocked() && !m_tab->isSourceMode()
                           && md::siblingSection(m_items, item.id, up) >= 0);
        connect(button, &QAbstractButton::clicked, this, [this, button, name, up, id = item.id] {
            const bool hadFocus = button->hasFocus();
            if (!m_tab || !m_tab->moveSection(id, up))
                return;
            m_rebuildTimer.stop();
            rebuild();
            // The row is a new one: the keyboard carries on where it was.
            for (PaneRow *row : std::as_const(m_rows))
                if (auto *same = row->isSelected() && hadFocus ? row->findChild<QAbstractButton *>(name) : nullptr)
                    same->isEnabled() ? same->setFocus() : row->setFocus();
        });
        layout->addWidget(button);
    };
    add(QStringLiteral("arrow-up"), tr("Move section up"), QStringLiteral("moveSectionUp"), true);
    add(QStringLiteral("arrow-down"), tr("Move section down"), QStringLiteral("moveSectionDown"), false);
    return controls;
}

void ContentsPane::refreshTheme()
{
    StudioPane::refreshTheme();
    const Palette p = currentPalette();
    m_cardTitle->setStyleSheet(QStringLiteral("color: %1; font-size: 15pt; font-weight: 600;")
                                   .arg(p.ink.name()));
    m_cardCount->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                   .arg(p.secondary.name())
                                   .arg(Typography::small));
    for (int i = 0; i < m_rows.size() && i < m_items.size(); ++i)
        styleRow(m_rows[i], m_items[i], m_rows[i]->isSelected());
    rebuild();
}

void ContentsPane::updateCurrentSection()
{
    if (!m_tab || m_items.isEmpty())
        return;
    // Typing moves the headings below it. Until they are looked up again, the
    // caret would seem to be in the wrong section.
    if (m_rebuildTimer.isActive())
        return;
    const int pos = m_tab->textCursor().position();
    int id = -1;
    for (const md::OutlineItem &item : m_items) {
        if (item.headingPos <= pos)
            id = item.id;
        else
            break;
    }
    if (id == m_currentId)
        return;
    m_currentId = id;
    for (int i = 0; i < m_rows.size() && i < m_items.size(); ++i)
        styleRow(m_rows[i], m_items[i], m_items[i].id == id);
}
