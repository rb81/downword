#include "SearchPane.h"

#include "DocumentTab.h"
#include "studio/PreferencesControls.h"
#include "studio/StudioIcons.h"
#include "studio/StudioTheme.h"
#include "DisplayPath.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

using namespace Studio;

namespace {

constexpr int kDocumentDelay = 180;
// Workspace searches read files, so they wait out a slow typist's pauses.
constexpr int kWorkspaceDelay = 400;
// Rows are made as they are scrolled to.
constexpr int kRowBatch = 60;

// A file or folder name shown whole, on as many lines as it takes.
QLabel *wrappingName(const QString &text, QWidget *parent)
{
    // Names often have no spaces, so they may also break after punctuation,
    // and anywhere in a very long run.
    QString breakable;
    int run = 0;
    for (const QChar ch : text) {
        breakable += ch;
        run = ch.isSpace() ? 0 : run + 1;
        if (QStringLiteral("-_./").contains(ch) || (run >= 24 && !ch.isHighSurrogate())) {
            breakable += QChar(0x200b);
            run = 0;
        }
    }
    auto *label = new QLabel(breakable, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setMinimumWidth(1);
    return label;
}

// Option chip (macOS DocumentSearchView.optionToggle): quiet bordered cap-
// sule label, accent tint and border when on. The font is set in code
// rather than QSS because style-sheet font changes are not reliably
// reflected in the widget's sizeHint (the label would clip).
QString chipStyleSheet(const Palette &p)
{
    return QStringLiteral(
               "QToolButton { color: %1; background: transparent; border: 1px solid %2;"
               " border-radius: 4px; padding: 0px 9px; min-height: 24px; max-height: 24px;"
               " font-size: %5pt; }"
               "QToolButton:checked { color: %3; background-color: %4; border-color: %3;"
               " font-weight: 600; }")
        .arg(p.ink.name(), p.line.name(), p.accent.name(), p.accentSoft.name())
        .arg(Typography::small);
}

QToolButton *makeChip(const QString &text, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    // setFont keeps the pre-polish fontMetrics honest for the minimum width
    // below; the rendered size comes from the widget-local QSS (the app-wide
    // QSS global rule would otherwise force 12pt).
    button->setFont(Typography::ui(Typography::small));
    button->setStyleSheet(chipStyleSheet(currentPalette()));
    // Room for the label plus the QSS padding and border (20px), with a
    // little slack for the semibold checked state.
    button->setMinimumWidth(button->fontMetrics().horizontalAdvance(text) + 22);
    return button;
}

QToolButton *makeChevron(const QString &iconName, const QString &help, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    const Palette p = currentPalette();
    button->setIcon(Studio::icon(iconName, p.secondary, Metrics::compactIcon));
    button->setIconSize(QSize(Metrics::compactIcon, Metrics::compactIcon));
    button->setFixedSize(Metrics::compactSize, Metrics::compactSize);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(help);
    button->setAccessibleName(help);
    stylePaneIconButton(button);
    return button;
}

} // namespace

SearchPane::SearchPane(QWidget *parent)
    : StudioPane(tr("Search"), parent)
{
    const Palette p = currentPalette();

    // ---- Controls ----
    auto *controls = new QWidget(this);
    auto *controlsLayout = new QVBoxLayout(controls);
    controlsLayout->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter,
                                       Metrics::paneGutter, Metrics::paneGutter);
    controlsLayout->setSpacing(Spacing::group);

    m_scope = new SegmentedControl(tr("Search in"), {tr("This Document"), tr("Workspace")}, controls);
    m_scope->setObjectName(QStringLiteral("searchScope"));
    m_scope->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_scope->hide();
    controlsLayout->addWidget(m_scope);

    m_field = new SearchField(tr("Find in document"), controls);
    m_prevButton = makeChevron(QStringLiteral("chevron-up"), tr("Previous match"), m_field);
    m_nextButton = makeChevron(QStringLiteral("chevron"), tr("Next match"), m_field);
    m_field->addTrailingWidget(m_prevButton);
    m_field->addTrailingWidget(m_nextButton);
    controlsLayout->addWidget(m_field);

    // Flows like the macOS ViewThatFits row: one line when the pane is wide
    // enough, wrapped when it is narrow.
    auto *optionsRow = new FlowLayout(0, 6, 6);
    m_caseButton = makeChip(tr("Case sensitive"), controls);
    m_wholeButton = makeChip(tr("Whole words"), controls);
    m_replaceToggle = makeChip(tr("Replace"), controls);
    optionsRow->addWidget(m_caseButton);
    optionsRow->addWidget(m_wholeButton);
    optionsRow->addWidget(m_replaceToggle);
    controlsLayout->addLayout(optionsRow);

    // Replace region (document scope only), shown when Replace is on.
    m_replaceRow = new QWidget(controls);
    auto *replaceLayout = new QVBoxLayout(m_replaceRow);
    replaceLayout->setContentsMargins(0, 0, 0, 0);
    replaceLayout->setSpacing(Spacing::group);

    m_replaceField = new SearchField(tr("Replace with"), m_replaceRow);
    m_replaceField->setIconVisible(false); // macOS replacement field has no leading glyph
    replaceLayout->addWidget(m_replaceField);

    auto *replaceButtons = new QHBoxLayout;
    replaceButtons->setContentsMargins(0, 0, 0, 0);
    replaceButtons->setSpacing(8);
    replaceButtons->addStretch(1);
    m_replaceButton = new SecondaryButton(tr("Replace"), m_replaceRow);
    m_replaceAllButton = new SecondaryButton(tr("Replace All"), m_replaceRow);
    replaceButtons->addWidget(m_replaceButton);
    replaceButtons->addWidget(m_replaceAllButton);
    replaceLayout->addLayout(replaceButtons);
    controlsLayout->addWidget(m_replaceRow);
    m_replaceRow->hide();

    contentLayout()->addWidget(controls);
    contentLayout()->addWidget(new Hairline(this));

    // ---- Results ----
    m_resultsHolder = new QWidget(this);
    m_stack = new QVBoxLayout(m_resultsHolder);
    m_stack->setContentsMargins(0, 0, 0, 0);
    m_stack->setSpacing(0);
    contentLayout()->addWidget(m_resultsHolder, 1);

    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(kDocumentDelay);
    connect(&m_refreshTimer, &QTimer::timeout, this, &SearchPane::refresh);

    connect(m_field, &SearchField::textChanged, this, [this] {
        m_currentMatch = -1; // macOS resetDocumentSearchSelection
        scheduleRefresh();
    });
    connect(m_field, &SearchField::returnPressed, this, [this] {
        if (searchesWorkspace())
            refresh();
        else
            stepMatch(1);
    });
    connect(m_scope, &SegmentedControl::selected, this, [this](int index) {
        setScope(index == 1);
        m_field->focusField();
    });
    connect(m_prevButton, &QToolButton::clicked, this, [this] { stepMatch(-1); });
    connect(m_nextButton, &QToolButton::clicked, this, [this] { stepMatch(1); });
    connect(m_caseButton, &QToolButton::toggled, this, [this] {
        m_currentMatch = -1;
        refresh();
    });
    connect(m_wholeButton, &QToolButton::toggled, this, [this] {
        m_currentMatch = -1;
        refresh();
    });
    connect(m_replaceToggle, &QToolButton::toggled, this, [this](bool on) {
        updateReplaceVisibility();
        if (on)
            m_replaceField->focusField();
    });
    connect(m_replaceButton, &QPushButton::clicked, this, &SearchPane::replaceCurrent);
    connect(m_replaceAllButton, &QPushButton::clicked, this, &SearchPane::replaceAll);
    connect(m_replaceField, &SearchField::returnPressed, this, &SearchPane::replaceCurrent);

    refresh();
}

void SearchPane::setDocument(DocumentTab *tab)
{
    if (m_tab == tab)
        return;
    if (m_tab)
        disconnect(m_tab, &QTextEdit::textChanged, this, nullptr);
    m_tab = tab;
    if (m_tab)
        // Widget-level textChanged follows source-mode document swaps.
        connect(m_tab, &QTextEdit::textChanged, this,
                &SearchPane::scheduleRefresh);
    m_currentMatch = -1;
    refresh();
}

void SearchPane::setWorkspace(WorkspaceIndex *index, std::function<QHash<QString, QString>()> openText)
{
    m_index = index;
    m_openText = std::move(openText);
    connect(index, &WorkspaceIndex::found, this, &SearchPane::showFound);
    connect(index, &WorkspaceIndex::changed, this, [this] {
        updateScope();
        if (!m_index->isReady()) { // another folder
            m_found = {};
            m_hasFound = false;
        }
        if (searchesWorkspace())
            refresh();
    });
    updateScope();
}

bool SearchPane::searchesWorkspace() const
{
    return m_inWorkspace && m_index && !m_index->root().isEmpty();
}

void SearchPane::setScope(bool workspace)
{
    if (m_inWorkspace == workspace)
        return;
    m_inWorkspace = workspace;
    m_currentMatch = -1;
    updateScope();
    refresh();
}

void SearchPane::updateScope()
{
    const bool hasWorkspace = m_index && !m_index->root().isEmpty();
    if (!hasWorkspace) {
        m_found = {};
        m_hasFound = false;
        if (m_inWorkspace) {
            m_inWorkspace = false;
            refresh();
        }
    }
    const bool workspace = searchesWorkspace();
    m_scope->setVisible(hasWorkspace);
    m_scope->setCurrent(workspace ? 1 : 0);
    const QString prompt = workspace ? tr("Find in workspace") : tr("Find in document");
    m_field->lineEdit()->setPlaceholderText(prompt);
    m_field->lineEdit()->setAccessibleName(prompt);
    m_prevButton->setVisible(!workspace);
    m_nextButton->setVisible(!workspace);
    m_replaceToggle->setVisible(!workspace);
    m_refreshTimer.setInterval(workspace ? kWorkspaceDelay : kDocumentDelay);
    updateReplaceVisibility();
}

void SearchPane::findInDocument(bool replace)
{
    setScope(false);
    m_replaceToggle->setChecked(replace);
    if (m_tab) {
        const QString selected = m_tab->textCursor().selectedText();
        if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator))
            m_field->setText(selected);
    }
    m_field->focusField();
    m_field->lineEdit()->selectAll();
}

void SearchPane::focusField()
{
    if (!m_replaceRow->isHidden())
        m_replaceField->focusField();
    else
        m_field->focusField();
}

QString SearchPane::query() const
{
    return m_field->text();
}

void SearchPane::showEvent(QShowEvent *event)
{
    StudioPane::showEvent(event);
    if (searchesWorkspace())
        m_index->refreshIfStale();
    if (m_isStale)
        refresh();
}

md::SearchOptions SearchPane::options() const
{
    md::SearchOptions opts;
    opts.caseSensitive = m_caseButton->isChecked();
    opts.wholeWords = m_wholeButton->isChecked();
    return opts;
}

void SearchPane::scheduleRefresh()
{
    m_refreshTimer.start();
}

void SearchPane::refreshTheme()
{
    StudioPane::refreshTheme();
    const Palette p = currentPalette();
    for (QToolButton *chip : {m_caseButton, m_wholeButton, m_replaceToggle})
        chip->setStyleSheet(chipStyleSheet(p));
    m_prevButton->setIcon(Studio::icon(QStringLiteral("chevron-up"), p.secondary, Metrics::compactIcon));
    m_nextButton->setIcon(Studio::icon(QStringLiteral("chevron"), p.secondary, Metrics::compactIcon));
    for (QToolButton *button : {m_prevButton, m_nextButton})
        stylePaneIconButton(button);
    rebuildRows();
}

void SearchPane::refresh()
{
    m_refreshTimer.stop();
    if (searchesWorkspace()) {
        searchWorkspace();
        return;
    }
    m_isStale = false;
    m_matches = m_tab ? md::matches(m_tab->document(), m_field->text(), options())
                      : QList<md::SearchMatch>();
    if (m_currentMatch >= m_matches.size())
        m_currentMatch = -1;
    m_prevButton->setEnabled(!m_matches.isEmpty());
    m_nextButton->setEnabled(!m_matches.isEmpty());
    m_replaceButton->setEnabled(!m_matches.isEmpty());
    m_replaceAllButton->setEnabled(!m_matches.isEmpty());
    rebuildRows();
}

void SearchPane::searchWorkspace()
{
    m_isStale = !isVisible();
    if (m_isStale)
        return;
    if (m_field->text().isEmpty()) {
        m_found = {};
        m_hasFound = false;
        // Also calls off a search still running.
        m_index->search({}, options(), {});
        rebuildRows();
        return;
    }
    // The last results stay until the new ones are in.
    m_index->search(m_field->text(), options(), m_openText ? m_openText() : QHash<QString, QString>());
    if (m_found.files.isEmpty()) {
        m_hasFound = false;
        rebuildRows();
    }
}

void SearchPane::showFound(const workspace::Matches &found)
{
    if (!searchesWorkspace() || found.query != m_field->text() || found.query.isEmpty())
        return;
    const bool isSameSearch = m_hasFound && found.query == m_found.query
        && found.options.caseSensitive == m_found.options.caseSensitive
        && found.options.wholeWords == m_found.options.wholeWords;
    const int shown = isSameSearch ? m_shownEntries : 0;
    const int scrolled = isSameSearch && m_scroll ? m_scroll->verticalScrollBar()->value() : 0;
    m_found = found;
    m_hasFound = true;
    rebuildRows();
    if (m_scroll && scrolled > 0) {
        addRows(shown - m_shownEntries);
        m_scroll->widget()->adjustSize();
        m_scroll->verticalScrollBar()->setValue(scrolled);
    }
}

void SearchPane::showMessage(const QString &text)
{
    m_stack->addWidget(new EmptyNote(text, true, m_resultsHolder));
}

void SearchPane::rebuildRows()
{
    const int holderIndex = contentLayout()->indexOf(m_resultsHolder);
    contentLayout()->removeWidget(m_resultsHolder);
    m_resultsHolder->hide();
    m_resultsHolder->deleteLater();
    m_rows.clear();
    m_entries.clear();
    m_shownEntries = 0;
    m_scroll = nullptr;

    m_resultsHolder = new QWidget;
    m_stack = new QVBoxLayout(m_resultsHolder);
    m_stack->setContentsMargins(0, 0, 0, 0);
    m_stack->setSpacing(0);
    contentLayout()->insertWidget(holderIndex, m_resultsHolder, 1);

    const bool inWorkspace = searchesWorkspace();
    QString summary;
    int widest = 0;
    if (m_field->text().isEmpty()) {
        showMessage(inWorkspace ? tr("Search the text of every Markdown document in this folder.")
                                : tr("Search across the current document, including tables and footnotes."));
    } else if (inWorkspace && !m_hasFound) {
        m_stack->addSpacing(40);
        auto *spinner = new Spinner(Metrics::compactIcon, m_resultsHolder);
        spinner->setAccessibleName(tr("Searching"));
        m_stack->addWidget(spinner, 0, Qt::AlignHCenter);
    } else if (inWorkspace ? m_found.files.isEmpty() : m_matches.isEmpty()) {
        showMessage(tr("No matches. Try another term or search option."));
    } else if (inWorkspace) {
        for (int file = 0; file < m_found.files.size(); ++file) {
            m_entries.append({file, -1});
            const int matches = int(m_found.files[file].matches.size());
            widest = qMax(widest, matches);
            for (int match = 0; match < matches; ++match)
                m_entries.append({file, match});
        }
        const int count = m_found.count();
        const QString matches = count == 1 ? tr("1 match") : tr("%1 matches").arg(count);
        const qsizetype documents = m_found.files.size();
        summary = documents == 1 ? tr("%1 in 1 document").arg(matches)
                                 : tr("%1 in %2 documents").arg(matches).arg(documents);
    } else {
        widest = int(m_matches.size());
        for (int match = 0; match < widest; ++match)
            m_entries.append({-1, match});
        summary = widest == 1 ? tr("1 match") : tr("%1 matches").arg(widest);
    }

    if (m_entries.isEmpty()) {
        m_stack->addStretch(1);
    } else {
        m_scroll = new QScrollArea(m_resultsHolder);
        m_scroll->setWidgetResizable(true);
        m_scroll->setFrameShape(QFrame::NoFrame);
        m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_scroll->setStyleSheet(QStringLiteral(
            "QScrollArea { background: transparent; border: none; }"
            "QScrollArea > QWidget > QWidget { background: transparent; }"));
        m_stack->addWidget(m_scroll, 1);

        auto *content = new QWidget;
        m_list = new QVBoxLayout(content);
        m_list->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter,
                                   Metrics::paneGutter);
        m_list->setSpacing(Spacing::row);
        auto *title = new SectionTitle(summary, content);
        title->setObjectName(QStringLiteral("searchSummary"));
        m_list->addWidget(title);
        m_list->addStretch(1);
        const QFontMetrics digits(Typography::mono(Typography::small, QFont::DemiBold));
        m_numberWidth = qMax(int(Metrics::actionIcon), digits.horizontalAdvance(QString::number(widest)) + 2);
        addRows(kRowBatch);
        m_scroll->setWidget(content);
        QScrollBar *bar = m_scroll->verticalScrollBar();
        const auto fill = [this, bar] {
            if (m_scroll && bar == m_scroll->verticalScrollBar() && bar->value() >= bar->maximum() - bar->pageStep())
                addRows(kRowBatch);
        };
        connect(bar, &QScrollBar::valueChanged, this, fill);
        connect(bar, &QScrollBar::rangeChanged, this, fill);
    }
    if (inWorkspace && m_hasFound) {
        if (QWidget *notes = workspaceNotes())
            m_stack->addWidget(notes);
    }
}

void SearchPane::addRows(int count)
{
    const int end = qMin(int(m_entries.size()), m_shownEntries + count);
    for (; m_shownEntries < end; ++m_shownEntries) {
        const Entry entry = m_entries[m_shownEntries];
        const int place = m_list->count() - 1; // before the stretch
        if (entry.file < 0) {
            PaneRow *row = matchRow(entry.match + 1, m_matches[entry.match].excerpt, entry.match == m_currentMatch);
            connect(row, &PaneRow::clicked, this, [this, match = entry.match] { navigateToMatch(match); });
            m_list->insertWidget(place, row);
        } else if (entry.match < 0) {
            m_list->insertWidget(place, fileHeader(m_found.files[entry.file]));
        } else {
            PaneRow *row = matchRow(entry.match + 1, m_found.files[entry.file].matches[entry.match].excerpt,
                                    isCurrentResult(entry.file, entry.match));
            connect(row, &PaneRow::clicked, this, [this, entry] { activateResult(entry.file, entry.match); });
            m_list->insertWidget(place, row);
        }
    }
}

PaneRow *SearchPane::matchRow(int number, const QString &excerpt, bool current)
{
    const Palette p = currentPalette();
    auto *row = new PaneRow;
    row->setLeadingText(QString::number(number));
    // setFont carries the monospace family; sizes come from the
    // widget-local QSS (the app-wide QSS overrides setFont sizes).
    row->leadingLabel()->setFont(Typography::mono(Typography::small, QFont::DemiBold));
    row->leadingLabel()->setFixedWidth(m_numberWidth);
    row->leadingLabel()->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    row->setTitleHtml(highlightedExcerpt(excerpt));
    row->titleLabel()->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; font-weight: 400;")
                                         .arg(p.ink.name())
                                         .arg(Typography::body));
    row->titleLabel()->setWordWrap(true);
    // At most two lines of the excerpt.
    row->titleLabel()->setMaximumHeight(
        2 * QFontMetricsF(Typography::ui(Typography::body)).lineSpacing() + 2);
    row->setMinimumHeight(Metrics::fieldHeight);
    const auto tintNumber = [row](bool selected) {
        const Palette pal = currentPalette();
        row->leadingLabel()->setStyleSheet(
            QStringLiteral("color: %1; font-size: %2pt; font-weight: 600;")
                .arg((selected ? pal.accent : pal.tertiary).name())
                .arg(Typography::small));
    };
    tintNumber(current);
    row->setSelected(current);
    connect(row, &PaneRow::selectionChanged, this, tintNumber);
    m_rows.append(row);
    return row;
}

QWidget *SearchPane::fileHeader(const workspace::FileMatches &file)
{
    auto *header = new QWidget;
    header->setObjectName(QStringLiteral("searchFile"));
    header->setToolTip(paths::location(file.path));
    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(Spacing::control, Spacing::block - Spacing::row, Spacing::control,
                               Spacing::control - Spacing::row);
    layout->setSpacing(Spacing::control);
    const Palette p = currentPalette();
    const auto style = [](const QColor &color, qreal size, int weight) {
        return QStringLiteral("color: %1; font-size: %2pt; font-weight: %3;").arg(color.name()).arg(size).arg(weight);
    };
    // Name and folder each have a line to themselves, so neither crowds the other.
    auto *names = new QVBoxLayout;
    names->setContentsMargins(0, 0, 0, 0);
    names->setSpacing(Spacing::detail);
    const QString title = QFileInfo(file.path).completeBaseName();
    auto *name = wrappingName(title, header);
    name->setObjectName(QStringLiteral("searchFileName"));
    name->setStyleSheet(style(p.ink, Typography::body, 500));
    names->addWidget(name);
    if (!file.location.isEmpty()) {
        auto *place = wrappingName(file.location, header);
        place->setStyleSheet(style(p.secondary, Typography::caption, 400));
        names->addWidget(place);
    }
    auto *count = new QLabel(QString::number(file.matches.size()), header);
    count->setStyleSheet(style(p.secondary, Typography::caption, 400));
    layout->addWidget(new IconView(QStringLiteral("page"), &Palette::secondary, Metrics::actionIcon, header), 0,
                      Qt::AlignTop);
    layout->addLayout(names, 1);
    layout->addWidget(count, 0, Qt::AlignTop);
    header->setAccessibleName(tr("%1, %2 matches").arg(title).arg(file.matches.size()));
    return header;
}

QWidget *SearchPane::workspaceNotes()
{
    const workspace::Listing &listing = m_index->listing();
    QStringList notes;
    if (m_found.isLimited)
        notes << tr("Too many matches to show them all. Refine your search to narrow the results.");
    if (listing.isTruncated)
        notes << tr("This folder is too large to search completely. Some documents may be missing.");
    if (!listing.error.isEmpty())
        notes << listing.error;
    if (notes.isEmpty())
        return nullptr;
    auto *footer = new QWidget(m_resultsHolder);
    auto *outer = new QVBoxLayout(footer);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(new Hairline(footer));
    auto *inner = new QVBoxLayout;
    inner->setContentsMargins(Metrics::paneGutter + Spacing::control, Spacing::control,
                              Metrics::paneGutter + Spacing::control, Spacing::control);
    inner->setSpacing(Spacing::detail);
    for (const QString &note : std::as_const(notes)) {
        auto *label = new QLabel(note, footer);
        label->setObjectName(QStringLiteral("searchNote"));
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;")
                                 .arg(currentPalette().secondary.name())
                                 .arg(Typography::caption));
        inner->addWidget(label);
    }
    if (!listing.error.isEmpty()) {
        auto *retry = new ActionButton(tr("Retry Search"), ActionButton::Link);
        connect(retry, &QAbstractButton::clicked, m_index, &WorkspaceIndex::refresh);
        inner->addWidget(retry, 0, Qt::AlignLeft);
    }
    outer->addLayout(inner);
    return footer;
}

bool SearchPane::isCurrentResult(int file, int match) const
{
    return match == m_openedMatch && m_found.files[file].path == m_openedFile;
}

void SearchPane::activateResult(int file, int match)
{
    const workspace::FileMatches opened = m_found.files[file];
    m_openedFile = opened.path;
    m_openedMatch = match;
    for (int entry = 0, row = 0; entry < m_shownEntries; ++entry) {
        if (m_entries[entry].match >= 0)
            m_rows[row++]->setSelected(m_entries[entry].file == file && m_entries[entry].match == match);
    }
    emit resultActivated(opened, match);
}

QString SearchPane::highlightedExcerpt(const QString &excerpt) const
{
    const Palette p = currentPalette();
    QString html = excerpt.toHtmlEscaped();
    // Wrap match ranges in accent spans. Ranges are computed on the plain
    // text, so map them through the escaped string by rebuilding it.
    const auto ranges = md::matchRanges(excerpt, m_field->text(), options());
    if (ranges.isEmpty())
        return html;

    QString result;
    int cursor = 0;
    for (const auto &range : ranges) {
        result += excerpt.mid(cursor, range.first - cursor).toHtmlEscaped();
        result += QStringLiteral("<span style=\"color: %1; background-color: %2; font-weight: 500;\">%3</span>")
                      .arg(p.accent.name(), p.selected.name())
                      .arg(excerpt.mid(range.first, range.second).toHtmlEscaped());
        cursor = range.first + range.second;
    }
    result += excerpt.mid(cursor).toHtmlEscaped();
    return result;
}

void SearchPane::navigateToMatch(int index)
{
    if (index < 0 || index >= m_matches.size())
        return;
    m_currentMatch = index;
    if (index >= m_shownEntries)
        addRows(index + 1 - m_shownEntries);
    for (int i = 0; i < m_rows.size(); ++i)
        m_rows[i]->setSelected(i == index);
    // A row made just now has no place yet.
    QTimer::singleShot(0, m_rows[index], [this, row = m_rows[index]] {
        if (m_scroll)
            m_scroll->ensureWidgetVisible(row, 0, Metrics::paneGutter);
    });
    const md::SearchMatch &match = m_matches[index];
    emit navigateRequested(match.pos, match.length);
}

void SearchPane::stepMatch(int delta)
{
    if (m_matches.isEmpty())
        return;
    int index;
    if (m_currentMatch < 0)
        index = delta > 0 ? 0 : m_matches.size() - 1;
    else
        index = (m_currentMatch + delta + m_matches.size()) % m_matches.size();
    navigateToMatch(index);
}

void SearchPane::replaceCurrent()
{
    if (!m_tab || m_tab->isLocked() || m_matches.isEmpty())
        return;
    if (m_currentMatch < 0) { // show what would be replaced first
        stepMatch(1);
        return;
    }
    const md::SearchMatch match = m_matches[m_currentMatch];
    const int index = m_currentMatch;

    QTextCursor cursor(m_tab->document());
    cursor.setPosition(match.pos);
    cursor.setPosition(match.pos + match.length, QTextCursor::KeepAnchor);
    cursor.insertText(m_replaceField->text());

    // The replaced match is gone; the match now at the same index is the
    // next one (macOS replaceCurrentSearchMatch advances).
    refresh();
    if (!m_matches.isEmpty())
        navigateToMatch(qMin(index, m_matches.size() - 1));
}

void SearchPane::replaceAll()
{
    if (!m_tab || m_tab->isLocked() || m_matches.isEmpty())
        return;
    const QString replacement = m_replaceField->text();

    // Reverse document order so earlier positions stay valid, and one edit
    // block so the whole operation is a single undo step (macOS
    // testReplaceAllIsOneUndoableOperation).
    QTextCursor cursor(m_tab->document());
    cursor.beginEditBlock();
    for (int i = m_matches.size() - 1; i >= 0; --i) {
        cursor.setPosition(m_matches[i].pos);
        cursor.setPosition(m_matches[i].pos + m_matches[i].length, QTextCursor::KeepAnchor);
        cursor.insertText(replacement);
    }
    cursor.endEditBlock();

    m_currentMatch = -1;
    refresh();
}

void SearchPane::updateReplaceVisibility()
{
    m_replaceRow->setVisible(m_replaceToggle->isChecked() && !searchesWorkspace());
}
