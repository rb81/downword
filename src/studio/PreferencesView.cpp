#include "SpellChecker.h"
#include "PreferencesView.h"

#include "AppPreferences.h"
#include "PreferencesControls.h"
#include "ProviderSettings.h"
#include "StudioIcons.h"
#include "StudioPaneComponents.h"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include "SettingsMirror.h"
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>

#include <utility>

namespace Studio {

namespace {

constexpr int kResultsPage = 4;

const QList<PreferencesCategory> kCategories{PreferencesCategory::General, PreferencesCategory::Documents,
                                             PreferencesCategory::Assistant, PreferencesCategory::Storage};

// A row of text that fills on hover: the navigation and the search results.
class NavigationRow : public QAbstractButton
{
public:
    NavigationRow(const QString &title, const QString &detail = {}) : m_detail(detail)
    {
        setText(title);
        setAccessibleName(title);
        setAccessibleDescription(detail);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::StrongFocus);
        setFixedHeight(detail.isEmpty() ? Metrics::fieldHeight : 52);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override { return {160, height()}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (isChecked() || underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(isChecked() ? c.selected : c.hover);
            p.drawRoundedRect(rect(), Metrics::rowRadius, Metrics::rowRadius);
        }
        const QRect text = rect().adjusted(Spacing::group, 0, m_detail.isEmpty() ? 0 : -32, 0);
        p.setFont(Typography::ui(Typography::body, QFont::Medium));
        p.setPen(isChecked() ? c.accent : c.ink);
        p.drawText(m_detail.isEmpty() ? text : text.adjusted(0, 8, 0, -height() / 2), Qt::AlignVCenter | Qt::AlignLeft, this->text());
        if (!m_detail.isEmpty()) {
            p.setFont(Typography::ui(Typography::small));
            p.setPen(c.secondary);
            p.drawText(text.adjusted(0, height() / 2, 0, -8), Qt::AlignVCenter | Qt::AlignLeft, m_detail);
            paintIcon(p, QPointF(width() - 28, (height() - 16) / 2), QStringLiteral("chevron-right"), c.secondary, 16);
        }
        if (hasFocus()) {
            p.setPen(QPen(c.accent, 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), Metrics::rowRadius, Metrics::rowRadius);
        }
    }

private:
    QString m_detail;
};

// Side by side when there is room, one above the other when there isn't.
class SideBySide : public QWidget
{
public:
    SideBySide(QWidget *main, QWidget *side) : m_layout(new QBoxLayout(QBoxLayout::LeftToRight, this))
    {
        m_layout->setContentsMargins(0, 0, 0, 0);
        m_layout->setSpacing(Spacing::section);
        m_layout->addWidget(main, 1);
        m_layout->addWidget(side, 0, Qt::AlignTop | Qt::AlignLeft);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        const auto direction = width() < 560 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (m_layout->direction() != direction)
            m_layout->setDirection(direction);
        QWidget::resizeEvent(event);
    }

private:
    QBoxLayout *m_layout;
};

void separate(QVBoxLayout *layout)
{
    layout->addWidget(new Hairline);
}

} // namespace

PreferencesView::PreferencesView(ai::Settings *settings, Hooks hooks, QWidget *parent)
    : QWidget(parent), m_settings(settings), m_hooks(std::move(hooks))
{
    setObjectName(QStringLiteral("preferencesView"));
    setFocusPolicy(Qt::ClickFocus);
    m_worker.setMaxThreadCount(1);
    m_session.begin(DocumentPreferences::defaults());

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QWidget(this);
    header->setFixedHeight(Metrics::headerHeight);
    auto *headerRow = new QHBoxLayout(header);
    headerRow->setContentsMargins(Metrics::headerGutter, 0, Metrics::headerGutter, 0);
    headerRow->addWidget(new Text(tr("Preferences"), &Palette::ink, Typography::paneTitle, QFont::DemiBold), 1);
    auto *back = new ActionButton(tr("Back to document"), ActionButton::Secondary, QStringLiteral("corner-down-left"));
    back->setObjectName(QStringLiteral("backToDocument"));
    back->setToolTip(tr("Back to document (Esc)"));
    connect(back, &QAbstractButton::clicked, this, &PreferencesView::closeRequested);
    headerRow->addWidget(back);
    root->addWidget(header);
    root->addWidget(new Hairline(this));
    root->addWidget(buildBanner());

    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    root->addLayout(body, 1);
    body->addWidget(buildNavigation());

    auto *main = new QVBoxLayout;
    main->setSpacing(0);
    main->addWidget(buildCompactBar());
    m_pages = new QStackedWidget(this);
    main->addWidget(m_pages, 1);
    body->addLayout(main, 1);

    buildGeneral();
    buildDocuments();
    buildAssistant();
    buildStorage();
    m_results = addPage(tr("Search Settings"));
    m_results->setSpacing(Spacing::row);

    connect(&m_session, &PreferencesSession::changed, this, &PreferencesView::syncDefaults);
    connect(&m_session, &PreferencesSession::confirmationRequested, this, [this] {
        confirm(this, tr("Discard unsaved changes?"), tr("Your unsaved changes will be discarded."), tr("Discard Changes"),
                [this] { m_session.discardAndContinue(); }, tr("Keep Editing"), [this] {
                    m_session.cancelNavigation();
                    syncNavigation();
                });
    });
    connect(m_settings, &ai::Settings::changed, this, [this] { m_syncAssistant(); });

    syncDefaults();
    syncNavigation();
    updateCompact();
}

PreferencesView::~PreferencesView()
{
    m_worker.waitForDone();
}

// ---------------------------------------------------------------------- frame

QWidget *PreferencesView::buildBanner()
{
    m_banner = new QWidget(this);
    m_banner->setObjectName(QStringLiteral("workingBanner"));
    auto *layout = new QVBoxLayout(m_banner);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *row = new QHBoxLayout;
    row->setContentsMargins(Metrics::headerGutter, Spacing::control, Metrics::headerGutter, Spacing::control);
    row->setSpacing(Spacing::group);
    row->addWidget(new Spinner);
    row->addWidget(new Text(tr("The assistant is working on your document.")), 1);
    auto *back = new ActionButton(tr("Back to document"), ActionButton::Link);
    connect(back, &QAbstractButton::clicked, this, &PreferencesView::closeRequested);
    row->addWidget(back);
    auto *stop = new ActionButton(tr("Stop"), ActionButton::Secondary, QStringLiteral("player-stop"));
    stop->setObjectName(QStringLiteral("stopAssistant"));
    connect(stop, &QAbstractButton::clicked, this, &PreferencesView::stopRequested);
    row->addWidget(stop);
    layout->addLayout(row);
    layout->addWidget(new Hairline);
    m_banner->hide();
    return m_banner;
}

QWidget *PreferencesView::buildNavigation()
{
    m_navigation = new QWidget(this);
    m_navigation->setFixedWidth(Metrics::preferencesNavigation);
    auto *layout = new QVBoxLayout(m_navigation);
    layout->setContentsMargins(Spacing::group, Spacing::block, Spacing::group, Spacing::block);
    layout->setSpacing(Spacing::row);
    auto *search = new SearchField(tr("Search settings…"), m_navigation);
    connect(search, &SearchField::textChanged, this, &PreferencesView::searchEdited);
    m_searchFields << search;
    layout->addWidget(search);
    layout->addSpacing(Spacing::control);
    for (const PreferencesCategory category : kCategories) {
        auto *button = new NavigationRow(categoryTitle(category));
        button->setObjectName(QStringLiteral("prefsNavItem"));
        button->setCheckable(true);
        connect(button, &QAbstractButton::clicked, this, [this, category] {
            syncNavigation(); // a click alone must not move the selection
            select(category);
        });
        m_navButtons << button;
        layout->addWidget(button);
    }
    layout->addStretch(1);
    return m_navigation;
}

QWidget *PreferencesView::buildCompactBar()
{
    m_compactBar = new QWidget(this);
    m_compactBar->setObjectName(QStringLiteral("preferencesCompactBar"));
    auto *layout = new QHBoxLayout(m_compactBar);
    layout->setContentsMargins(Metrics::preferencesGutter, Spacing::group, Metrics::preferencesGutter, 0);
    layout->setSpacing(Spacing::group);
    m_categoryBox = new SelectBox(tr("Settings category"), m_compactBar);
    m_categoryBox->setMinimumWidth(180);
    for (const PreferencesCategory category : kCategories)
        m_categoryBox->addItem(categoryTitle(category));
    connect(m_categoryBox, &QComboBox::activated, this, [this](int index) { select(kCategories[index]); });
    layout->addWidget(m_categoryBox);
    auto *search = new SearchField(tr("Search settings…"), m_compactBar);
    connect(search, &SearchField::textChanged, this, &PreferencesView::searchEdited);
    m_searchFields << search;
    layout->addWidget(search, 1);
    return m_compactBar;
}

QVBoxLayout *PreferencesView::addPage(const QString &title)
{
    auto *area = new QScrollArea;
    area->setObjectName(QStringLiteral("preferencesPage"));
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *page = new QWidget;
    auto *outer = new QHBoxLayout(page);
    outer->setContentsMargins(Metrics::preferencesGutter, Spacing::section, Metrics::preferencesGutter, Metrics::preferencesGutter);
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("preferencesContent"));
    content->setMaximumWidth(Metrics::preferencesContent);
    outer->addWidget(content, 1000);
    outer->addStretch(1);
    auto *column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(Spacing::group);
    column->addWidget(new Text(title, &Palette::ink, Typography::preferencesTitle, QFont::DemiBold));
    auto *body = new QVBoxLayout;
    body->setSpacing(Spacing::group);
    column->addLayout(body);
    column->addStretch(1);
    area->setWidget(page);
    m_pages->addWidget(area);
    return body;
}

void PreferencesView::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.fillRect(rect(), c.page);
    if (!m_navigation->isHidden()) {
        const QRect navigation = m_navigation->geometry();
        p.fillRect(navigation, c.panel);
        p.fillRect(QRect(navigation.right(), navigation.y(), 1, navigation.height()), c.line);
    }
}

void PreferencesView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() != Qt::Key_Escape) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (m_query.isEmpty())
        emit closeRequested();
    else
        searchEdited({});
}

void PreferencesView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateCompact();
}

void PreferencesView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_category == PreferencesCategory::Storage)
        measure();
}

void PreferencesView::updateCompact()
{
    const bool compact = width() < Metrics::preferencesCompact - Metrics::railWidth;
    m_navigation->setVisible(!compact);
    m_compactBar->setVisible(compact);
}

void PreferencesView::focusSearch()
{
    // One in the sidebar, one in the narrow layout's bar.
    for (SearchField *field : std::as_const(m_searchFields)) {
        if (field->isVisible())
            field->focusField();
    }
}

void PreferencesView::refreshTheme()
{
    for (SearchField *field : std::as_const(m_searchFields))
        field->refreshTheme();
    m_syncGeneral();
    for (QWidget *widget : findChildren<QWidget *>())
        widget->update();
    update();
}

void PreferencesView::setWorking(const QSet<QString> &profiles)
{
    m_banner->setVisible(!profiles.isEmpty());
    m_providers->setActiveProfiles(profiles);
}

// ----------------------------------------------------------------- navigation

void PreferencesView::open(PreferencesCategory category)
{
    m_session.begin(DocumentPreferences::defaults());
    m_syncGeneral();
    m_syncAssistant();
    m_syncStorage();
    showCategory(category);
}

void PreferencesView::leave(std::function<void()> action)
{
    m_session.requestNavigation([this, action = std::move(action)] {
        m_providers->showList();
        action();
    });
}

void PreferencesView::select(PreferencesCategory category)
{
    if (category == m_category && m_query.isEmpty())
        return;
    m_session.requestNavigation([this, category] { showCategory(category); });
}

void PreferencesView::showCategory(PreferencesCategory category)
{
    delete m_outline;
    m_category = category;
    m_query.clear();
    m_providers->showList();
    syncNavigation();
    auto *area = static_cast<QScrollArea *>(m_pages->currentWidget());
    area->verticalScrollBar()->setValue(0);
    if (category == PreferencesCategory::Storage && isVisible())
        measure();
}

void PreferencesView::syncNavigation()
{
    const int index = int(kCategories.indexOf(m_category));
    const bool searching = !m_query.isEmpty();
    for (int i = 0; i < m_navButtons.size(); ++i)
        m_navButtons[i]->setChecked(i == index && !searching);
    m_categoryBox->setCurrentIndex(index);
    m_categoryBox->update();
    for (SearchField *field : std::as_const(m_searchFields)) {
        if (field->text() != m_query) {
            const QSignalBlocker blocker(field);
            field->setText(m_query);
        }
    }
    m_pages->setCurrentIndex(searching ? kResultsPage : index);
}

void PreferencesView::searchEdited(const QString &query)
{
    if (query.trimmed().isEmpty()) {
        m_query.clear();
        syncNavigation();
        return;
    }
    // The first letter leaves the page, so that is when to ask.
    m_session.requestNavigation([this, query] {
        m_query = query;
        m_providers->showList();
        showResults();
        syncNavigation();
    });
}

void PreferencesView::showResults()
{
    while (QLayoutItem *item = m_results->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    for (const PreferenceEntry &entry : PreferenceEntry::all()) {
        if (!entry.matches(m_query))
            continue;
        auto *row = new NavigationRow(entry.title, categoryTitle(entry.category));
        row->setObjectName(QStringLiteral("searchResult"));
        connect(row, &QAbstractButton::clicked, this, [this, entry] { openEntry(entry); });
        m_results->addWidget(row);
    }
    if (m_results->isEmpty())
        m_results->addWidget(new Text(tr("No matching settings. Try a different name or keyword."), &Palette::secondary));
}

void PreferencesView::openEntry(const PreferenceEntry &entry)
{
    showCategory(entry.category);
    if (entry.category == PreferencesCategory::Assistant)
        m_providers->openSetting(entry.section);
    // Once the page has its layout.
    QTimer::singleShot(0, this, [this, section = entry.section] { reveal(section); });
}

void PreferencesView::reveal(const QString &sectionId)
{
    auto *area = static_cast<QScrollArea *>(m_pages->currentWidget());
    auto *section = area->widget()->findChild<QWidget *>(sectionId);
    if (!section)
        return;
    area->widget()->layout()->activate();
    const int top = section->mapTo(area->widget(), QPoint(0, 0)).y();
    area->verticalScrollBar()->setValue(top - Spacing::section);
    outline(sectionId);
}

void PreferencesView::outline(const QString &sectionId)
{
    auto *page = static_cast<QScrollArea *>(m_pages->currentWidget())->widget();
    delete m_outline;
    m_found = sectionId;
    if (auto *section = page->findChild<QWidget *>(sectionId))
        m_outline = new FoundOutline(section, page);
}

// -------------------------------------------------------------------- general

void PreferencesView::buildGeneral()
{
    QVBoxLayout *page = addPage(categoryTitle(PreferencesCategory::General));

    auto *appearance = new SettingSection(QStringLiteral("general-appearance"), tr("Appearance"));
    auto *appearances = new AdaptiveGrid(120, 3);
    const struct { Appearance value; QString name; const char *icon; } modes[] = {
        {Appearance::System, tr("System"), "device-desktop"},
        {Appearance::Light, tr("Light"), "sun"},
        {Appearance::Dark, tr("Dark"), "moon"},
    };
    QList<std::function<void()>> syncs;
    for (const auto &mode : modes) {
        auto *card = new AppearanceCard(mode.value, mode.name, QString::fromLatin1(mode.icon));
        card->setObjectName(QStringLiteral("appearanceCard"));
        connect(card, &QAbstractButton::clicked, this, [this, value = mode.value] {
            setCurrentAppearance(value);
            m_syncGeneral();
            emit themeChanged();
        });
        syncs << [card, value = mode.value] { card->setChecked(currentAppearance() == value); };
        appearances->addWidget(card);
    }
    appearance->body()->addLayout(appearances);
    page->addWidget(appearance);
    separate(page);

    auto *theme = new SettingSection(QStringLiteral("general-theme"), tr("Color Theme"));
    auto *themes = new AdaptiveGrid(132);
    const QPair<Theme, QString> names[] = {
        {Theme::BurntOrange, tr("Burnt Orange")}, {Theme::Ocean, tr("Ocean")}, {Theme::Garnet, tr("Garnet")},
        {Theme::Marigold, tr("Marigold")}, {Theme::Iris, tr("Iris")}, {Theme::Lagoon, tr("Lagoon")},
        {Theme::Graphite, tr("Graphite")},
    };
    for (const auto &[value, name] : names) {
        auto *card = new ThemeCard(value, name);
        card->setObjectName(QStringLiteral("themeCard"));
        connect(card, &QAbstractButton::clicked, this, [this, value] {
            setCurrentTheme(value);
            m_syncGeneral();
            emit themeChanged();
        });
        syncs << [card, value] { card->setChecked(currentTheme() == value); };
        themes->addWidget(card);
    }
    theme->body()->addLayout(themes);
    page->addWidget(theme);
    separate(page);

    const auto toggleRow = [&](SettingSection *section, const AppPreferences::Toggle &preference, const QString &title,
                               const QString &detail, void (PreferencesView::*changed)() = nullptr) {
        auto *toggle = new Toggle(title);
        toggle->setObjectName(QString::fromLatin1(preference.key));
        connect(toggle, &QAbstractButton::clicked, this, [this, preference, changed](bool on) {
            preference.set(on);
            if (changed)
                emit(this->*changed)();
        });
        syncs << [toggle, preference] { toggle->setChecked(preference.isOn()); };
        section->body()->addWidget(new SettingRow(title, detail, toggle));
    };

    auto *cursor = new SettingSection(QStringLiteral("general-cursor"), tr("Cursor"));
    toggleRow(cursor, AppPreferences::terminalCursor, tr("Terminal Cursor"),
              tr("A thicker blinking caret in Document and Markdown views. Uses the system blink timing."),
              &PreferencesView::terminalCursorChanged);
    page->addWidget(cursor);
    separate(page);

    auto *opening = new SettingSection(QStringLiteral("general-opening"), tr("Opening"));
    toggleRow(opening, AppPreferences::resumeSession, tr("Resume last workspace and document"), {});
    toggleRow(opening, AppPreferences::hiddenFilesInDialogs, tr("Show hidden files in file dialogs"), {});
    toggleRow(opening, AppPreferences::aiFoldersInWorkspace, tr("Show AI folders in workspace"),
              tr("Includes .agents, .claude, .cursor, .copilot, and .codex. Other hidden files remain hidden."),
              &PreferencesView::aiFoldersChanged);
    page->addWidget(opening);
    separate(page);

    auto *writing = new SettingSection(QStringLiteral("writing-tools"), tr("Proofreading"));
    toggleRow(writing, AppPreferences::checkSpelling, tr("Check spelling"),
              tr("Spelling checks apply to rendered documents, not Markdown source."), &PreferencesView::spellingChanged);
    auto *problem = Text::warning({});
    problem->setObjectName(QStringLiteral("spellingProblem"));
    writing->body()->addWidget(problem);
    const auto explain = [problem] {
        const QString text = AppPreferences::checkSpelling.isOn() ? SpellChecker::instance()->problem() : QString();
        problem->setText(text);
        problem->setVisible(!text.isEmpty());
    };
    syncs << explain;
    connect(SpellChecker::instance(), &SpellChecker::changed, problem, explain);
    page->addWidget(writing);

    m_syncGeneral = [syncs] {
        for (const auto &sync : syncs)
            sync();
    };
    m_syncGeneral();
}

// ------------------------------------------------------------------ documents

void PreferencesView::buildDocuments()
{
    QVBoxLayout *page = addPage(categoryTitle(PreferencesCategory::Documents));
    page->addWidget(Text::note(tr("Defaults for new documents and existing documents without overrides.")));

    const auto edit = [this](auto change) {
        DocumentPreferences draft = m_session.draft();
        change(draft);
        m_session.setDraft(draft);
    };
    auto *controls = new QWidget;
    auto *controlColumn = new QVBoxLayout(controls);
    controlColumn->setContentsMargins(0, 0, 0, 0);
    controlColumn->setSpacing(Spacing::group);
    auto *typeface = new SettingSection(QStringLiteral("defaults-typeface"), tr("Typeface"));
    auto *body = new FontBox(tr("Body typeface"), tr("System font"));
    auto *heading = new FontBox(tr("Heading typeface"), tr("Same as body"));
    for (FontBox *box : {body, heading})
        box->setFixedWidth(200);
    connect(body, &QComboBox::activated, this, [edit, body] { edit([&](auto &d) { d.bodyFont = body->family(); }); });
    connect(heading, &QComboBox::activated, this, [edit, heading] { edit([&](auto &d) { d.headingFont = heading->family(); }); });
    typeface->body()->addWidget(new SettingRow(tr("Body"), {}, body));
    typeface->body()->addWidget(new SettingRow(tr("Headings"), {}, heading));
    controlColumn->addWidget(typeface);
    controlColumn->addWidget(new Hairline);

    auto *pageSection = new SettingSection(QStringLiteral("defaults-page"), tr("Page"));
    auto *format = new SegmentedControl(tr("Page format"), {tr("A4"), tr("Letter")});
    connect(format, &SegmentedControl::selected, this, [edit](int index) {
        edit([&](auto &d) { d.pageFormat = index ? DocumentPreferences::PageFormat::Letter : DocumentPreferences::PageFormat::A4; });
    });
    auto *size = new Stepper(tr("Text size"), int(DocumentPreferences::kMinimumFontSize), int(DocumentPreferences::kMaximumFontSize));
    size->setObjectName(QStringLiteral("textSize"));
    connect(size, &Stepper::valueChanged, this, [edit](int value) { edit([&](auto &d) { d.fontSize = value; }); });
    auto *direction = new SelectBox(tr("Text direction"));
    direction->setFixedWidth(200);
    direction->addItems({tr("Left to right"), tr("Right to left")});
    connect(direction, &QComboBox::activated, this, [edit](int index) { edit([&](auto &d) { d.rightToLeft = index == 1; }); });
    pageSection->body()->addWidget(new SettingRow(tr("Format"), {}, format));
    pageSection->body()->addWidget(new SettingRow(tr("Text size"), {}, size));
    pageSection->body()->addWidget(new SettingRow(tr("Direction"), {}, direction));
    controlColumn->addWidget(pageSection);
    controlColumn->addStretch(1);

    auto *preview = new PagePreview;
    page->addWidget(new SideBySide(controls, preview));
    separate(page);

    auto *images = new SettingSection(QStringLiteral("defaults-images"), tr("Images"));
    auto *remote = new Toggle(tr("Load remote images"));
    remote->setObjectName(QStringLiteral("remoteImages"));
    connect(remote, &QAbstractButton::clicked, this, [edit](bool on) { edit([&](auto &d) { d.loadRemoteImages = on; }); });
    images->body()->addWidget(new SettingRow(tr("Load remote images"),
        tr("Contacts image servers when documents load. Per-document permissions are kept."), remote));
    page->addWidget(images);
    separate(page);

    auto *buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, Spacing::control, 0, 0);
    buttons->setSpacing(Spacing::control);
    auto *restore = new ActionButton(tr("Restore Defaults"));
    restore->setObjectName(QStringLiteral("restoreDefaults"));
    auto *revert = new ActionButton(tr("Revert"));
    revert->setObjectName(QStringLiteral("revertDefaults"));
    auto *apply = new ActionButton(tr("Apply"), ActionButton::Primary);
    apply->setObjectName(QStringLiteral("applyDefaults"));
    connect(restore, &QAbstractButton::clicked, this, [this] { m_session.setDraft(DocumentPreferences()); });
    connect(revert, &QAbstractButton::clicked, this, [this] { m_session.revert(); });
    connect(apply, &QAbstractButton::clicked, this, &PreferencesView::applyDefaults);
    buttons->addWidget(restore);
    buttons->addStretch(1);
    buttons->addWidget(revert);
    buttons->addWidget(apply);
    page->addLayout(buttons);

    m_syncDefaults = [=, this] {
        const DocumentPreferences &draft = m_session.draft();
        body->setFamily(draft.bodyFont);
        heading->setFamily(draft.headingFont);
        format->setCurrent(draft.pageFormat == DocumentPreferences::PageFormat::Letter);
        size->setValue(qRound(draft.fontSize));
        direction->setCurrentIndex(draft.rightToLeft);
        remote->setChecked(draft.loadRemoteImages);
        preview->setPreferences(draft);
        restore->setEnabled(draft != DocumentPreferences());
        revert->setEnabled(m_session.hasDocumentChanges());
        apply->setEnabled(m_session.hasDocumentChanges());
    };
}

void PreferencesView::syncDefaults()
{
    m_syncDefaults();
}

void PreferencesView::applyDefaults()
{
    const DocumentPreferences merged = m_session.mergedOver(DocumentPreferences::defaults());
    merged.saveAsDefaults();
    m_session.didApply(merged);
    emit documentDefaultsChanged();
}

// ------------------------------------------------------------------ assistant

void PreferencesView::buildAssistant()
{
    QVBoxLayout *page = addPage(categoryTitle(PreferencesCategory::Assistant));
    auto *enabled = new SettingSection(QStringLiteral("ai-enabled"), {});
    auto *toggle = new Toggle(tr("Enable AI assistant"));
    toggle->setObjectName(QStringLiteral("enableAssistant"));
    connect(toggle, &QAbstractButton::clicked, m_settings, &ai::Settings::setEnabled);
    enabled->body()->addWidget(new SettingRow(tr("Enable AI assistant"),
        tr("The assistant sends the context you choose to your provider. Turning it off stops active work, and you'll see the first-use note again next time."),
        toggle));
    page->addWidget(enabled);
    auto *line = new Hairline;
    page->addWidget(line);
    m_providers = new ProviderSettings(m_settings, &m_session);
    page->addWidget(m_providers);
    connect(m_providers, &ProviderSettings::profileOpened, this, [this] {
        if (m_category == PreferencesCategory::Assistant && m_query.isEmpty())
            static_cast<QScrollArea *>(m_pages->currentWidget())->verticalScrollBar()->setValue(0);
    });
    connect(m_providers, &ProviderSettings::rebuilt, this, [this] {
        // The outlined section was replaced by a new one.
        if (m_outline && m_category == PreferencesCategory::Assistant)
            QTimer::singleShot(0, this, [this, section = m_found] { outline(section); });
    });
    m_syncAssistant = [this, toggle] { toggle->setChecked(m_settings->isEnabled()); };
    m_syncAssistant();
}

// -------------------------------------------------------------------- storage

void PreferencesView::buildStorage()
{
    QVBoxLayout *page = addPage(categoryTitle(PreferencesCategory::Storage));

    auto *usage = new SettingSection(QStringLiteral("storage-usage"), tr("On This Computer"));
    m_measuring = Text::note(tr("Measuring…"));
    m_usage = new StorageOverview;
    m_usage->hide();
    usage->body()->addWidget(m_measuring);
    usage->body()->addWidget(m_usage);
    page->addWidget(usage);
    separate(page);

    auto *retention = new SettingSection(QStringLiteral("storage-retention"), tr("Automatic Cleanup"));
    auto *after = new SelectBox(tr("Delete data after"));
    after->setFixedWidth(140);
    for (const int days : storage::CleanupPreferences::retentionChoices())
        after->addItem(days ? tr("%1 days").arg(days) : tr("Never"), days);
    connect(after, &QComboBox::activated, this, [after] {
        auto preferences = storage::CleanupPreferences::load();
        preferences.retentionDays = after->currentData().toInt();
        preferences.save();
    });
    retention->body()->addWidget(new SettingRow(tr("Delete data after"), {}, after));
    auto *missing = new Toggle(tr("Delete data for missing files"));
    missing->setObjectName(QStringLiteral("deleteMissing"));
    connect(missing, &QAbstractButton::clicked, this, [](bool on) {
        auto preferences = storage::CleanupPreferences::load();
        preferences.deletesDataForMissingFiles = on;
        preferences.save();
    });
    retention->body()->addWidget(new SettingRow(tr("Delete data for missing files"),
        tr("Leave off for external drives or cloud folders that may be temporarily unavailable."), missing));
    auto *explanation = new Disclosure(tr("What gets removed?"));
    explanation->body()->addWidget(Text::note(tr("A retention period removes stored chats, restore points, and document settings after that document has not been opened for that long. It also removes old recovery drafts, except the currently open draft. Never disables age-based deletion, but cleanup still removes abandoned untitled data and temporary images.")));
    retention->body()->addWidget(explanation);
    retention->body()->addSpacing(Spacing::control);
    auto *cleanRow = new QHBoxLayout;
    cleanRow->setSpacing(Spacing::block);
    cleanRow->addWidget(Text::note(tr("The open document and Markdown files are kept.")), 1);
    m_cleanUp = new ActionButton(tr("Clean up now"));
    m_cleanUp->setObjectName(QStringLiteral("cleanUp"));
    connect(m_cleanUp, &QAbstractButton::clicked, this, [this] {
        confirm(this, tr("Clean Up Stored Data?"),
                tr("Removes abandoned untitled AI sessions, older untitled recovery drafts that cannot be recovered, and leftover temporary image folders. It also removes saved-document data past your retention period and, if enabled, AI history for files confirmed missing. Recovery drafts older than the selected retention period are removed unless currently open; with Never, the newest untitled draft is kept. The open document and Markdown files are kept."),
                tr("Clean Up"), [this] { cleanUp(); });
    });
    cleanRow->addWidget(m_cleanUp);
    retention->body()->addLayout(cleanRow);
    page->addWidget(retention);
    separate(page);

    auto *history = new SettingSection(QStringLiteral("storage-history"), tr("AI History"));
    history->body()->addWidget(Text::note(tr("These actions affect every document. Markdown files, provider settings, and API keys are kept.")));
    auto *chats = new ActionButton(tr("Clear Chats"), ActionButton::Destructive);
    chats->setObjectName(QStringLiteral("clearChats"));
    connect(chats, &QAbstractButton::clicked, this, [this] { clearHistory(false); });
    history->body()->addWidget(new SettingRow(tr("Conversations"), tr("Keep earlier AI edits available to restore."), chats));
    auto *versions = new ActionButton(tr("Clear Chats + Version History"), ActionButton::Destructive);
    versions->setObjectName(QStringLiteral("clearVersions"));
    connect(versions, &QAbstractButton::clicked, this, [this] { clearHistory(true); });
    history->body()->addWidget(new SettingRow(tr("Conversations & versions"),
        tr("Also remove the ability to restore earlier AI edits."), versions));
    page->addWidget(history);
    separate(page);

    auto *lists = new SettingSection(QStringLiteral("storage-lists"), tr("Lists"));
    const auto listRow = [&](const QString &title, const QString &detail, const char *name, void (PreferencesView::*request)()) {
        auto *clear = new ActionButton(tr("Clear"));
        clear->setObjectName(QString::fromLatin1(name));
        clear->setAccessibleName(tr("Clear %1").arg(title));
        connect(clear, &QAbstractButton::clicked, this, [this, request] {
            emit(this->*request)();
            m_syncStorage();
        });
        lists->body()->addWidget(new SettingRow(title, detail, clear));
        return clear;
    };
    auto *recents = listRow(tr("Recent documents"), tr("Empties the list in the Documents pane. The files are kept."),
                            "clearRecents", &PreferencesView::clearRecentsRequested);
    auto *workspaces = listRow(tr("Saved workspaces"), tr("Forgets the folders you opened. Their contents are kept."),
                               "clearWorkspaces", &PreferencesView::clearWorkspacesRequested);
    auto *location = Text::note(tr("Settings are stored in %1").arg(SettingsMirror::storedFileName()));
    location->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lists->body()->addSpacing(Spacing::control);
    lists->body()->addWidget(location);
    page->addWidget(lists);

    m_syncStorage = [=] {
        const auto preferences = storage::CleanupPreferences::load();
        after->setCurrentIndex(qMax(0, after->findData(preferences.retentionDays)));
        missing->setChecked(preferences.deletesDataForMissingFiles);
        const QSettings settings;
        recents->setEnabled(!settings.value(QStringLiteral("recents/documents")).toStringList().isEmpty());
        workspaces->setEnabled(!settings.value(QStringLiteral("workspace/saved")).toStringList().isEmpty());
    };
    m_syncStorage();
}

void PreferencesView::measure()
{
    const int request = ++m_measurement;
    m_worker.start([this, request] {
        const storage::Usage usage = storage::measureUsage();
        QMetaObject::invokeMethod(this, [this, request, usage] {
            if (request != m_measurement)
                return;
            m_usage->setUsage(usage);
            m_usage->show();
            m_measuring->hide();
        }, Qt::QueuedConnection);
    });
}

void PreferencesView::cleanUp()
{
    if (m_cleaning)
        return;
    m_cleaning = true;
    m_cleanUp->setEnabled(false);
    m_cleanUp->setText(tr("Cleaning up…"));
    m_cleanUp->updateGeometry();
    auto preferences = storage::CleanupPreferences::load();
    storage::MaintenanceContext context = m_hooks.openDocuments ? m_hooks.openDocuments() : storage::MaintenanceContext();
    context.retentionCutoff = preferences.cutoff();
    context.deletesDataForMissingFiles = preferences.deletesDataForMissingFiles;
    m_worker.start([this, context] {
        const storage::MaintenanceResult result = storage::runMaintenance(context);
        QMetaObject::invokeMethod(this, [this, result] {
            m_cleaning = false;
            if (!result.hadFailures)
                storage::CleanupPreferences::noteSweep();
            m_cleanUp->setEnabled(true);
            m_cleanUp->setText(tr("Clean up now"));
            m_cleanUp->updateGeometry();
            measure();
            if (result.hadFailures)
                inform(this, tr("Cleanup Incomplete"), tr("Some stored data could not be removed. Please try again."));
            else
                inform(this, tr("Cleanup Complete"), result.removedAnything() ? tr("Data that was no longer needed is gone.")
                                                                             : tr("There was nothing to remove."));
        }, Qt::QueuedConnection);
    });
}

void PreferencesView::clearHistory(bool includingCheckpoints)
{
    confirm(this, includingCheckpoints ? tr("Clear all chats and version history?") : tr("Clear all chats?"),
            includingCheckpoints
                ? tr("Every conversation and every AI version-history entry, in every document, is deleted. You will no longer be able to restore earlier AI edits. Your documents, provider settings, and API keys are untouched.")
                : tr("Every conversation with the assistant, in every document, is deleted. Version history is kept, so you can still restore earlier AI edits. Your documents, provider settings, and API keys are untouched."),
            includingCheckpoints ? tr("Clear Chats + Version History") : tr("Clear Chats"), [this, includingCheckpoints] {
                const bool cleared = m_hooks.clearHistory && m_hooks.clearHistory(includingCheckpoints);
                measure();
                if (cleared)
                    inform(this, includingCheckpoints ? tr("Chats + Version History Cleared") : tr("Chats Cleared"), {});
                else
                    inform(this, tr("Some History Remains"), tr("Some stored data could not be removed. Please try again."));
            });
}

} // namespace Studio
