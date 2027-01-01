#include "MainWindow.h"

#include "DocumentImages.h"
#include "DocumentTab.h"
#include "Editing.h"
#include "ai/Workspace.h"
#include "markdown/Parser.h"
#include "storage/Storage.h"
#include "studio/AssistantPane.h"
#include "studio/Banner.h"
#include "studio/ContentsPane.h"
#include "studio/DocumentPane.h"
#include "studio/RenamePopover.h"
#include "studio/DocumentsPane.h"
#include "studio/EditorSurface.h"
#include "studio/PreferencesView.h"
#include "studio/SearchPane.h"
#include "studio/StudioHeader.h"
#include "studio/StudioIcons.h"
#include "studio/StudioRail.h"
#include "studio/StudioRibbon.h"
#include "studio/StudioStatusBar.h"
#include "studio/StudioTheme.h"
#include "studio/QuickOpen.h"
#include "studio/WorkspacePane.h"
#include "DisplayPath.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabBar>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include "Timing.h"
#include <QToolButton>
#include <QVBoxLayout>

#include <utility>

namespace {
constexpr int kAssistantPane = 4; // in rail order
constexpr int kDocumentPane = 5;
constexpr int kRecoveryIntervalMs = 30'000;
constexpr qint64 kUsageHintBytes = 250 * 1024 * 1024;
const QString kUsageHintSeen = QStringLiteral("storage/hasSeenUsageHint");
const QString kLastDocument = QStringLiteral("session/lastDocument");

// Escape does nothing: closing the question must not decide about the work.
bool ask(QWidget *parent, const QString &title, const QString &text, const QString &yes, const QString &no)
{
    QMessageBox box(QMessageBox::Question, title, title, QMessageBox::NoButton, parent);
    box.setInformativeText(text);
    QPushButton *accept = box.addButton(yes, QMessageBox::AcceptRole);
    box.addButton(no, QMessageBox::DestructiveRole);
    box.setDefaultButton(accept);
    box.exec();
    return box.clickedButton() == accept;
}
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Downword"));
    resize(1280, 860);

    // Apply the Studio theme application-wide.
    Studio::applyTo(qApp);

    // ---- Central layout ----
    // ┌──────┬─────────────────────────────────┐
    // │ rail │ header                           │
    // │      ├─────────────────────────────────┤
    // │      │ document tab bar            [+] │
    // │      ├─────────────────────────────────┤
    // │      │ ribbon                           │
    // │      ├──────────┬──────────────────────┤
    // │      │  panes   │ editor stack         │
    // │      ├──────────┴──────────────────────┤
    // │      │ status bar                       │
    // └──────┴─────────────────────────────────┘

    auto *central = new QWidget;
    auto *rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // ---- Rail ----
    m_rail = new StudioRail;
    const struct { const char *label; const char *icon; } panes[] = {
        {QT_TR_NOOP("Documents"), "documents"},
        {QT_TR_NOOP("Workspace"), "folder"},
        {QT_TR_NOOP("Contents"), "contents"},
        {QT_TR_NOOP("Search"), "search"},
        {QT_TR_NOOP("Writing assistant"), "assistant"},
        {QT_TR_NOOP("Document"), "document-style"},
    };
    int shortcut = 0;
    for (const auto &p : panes) {
        if (shortcut == kAssistantPane)
            m_rail->addDivider(kAssistantPane);
        m_rail->addPane(tr("%1 (Ctrl+%2)").arg(tr(p.label)).arg(++shortcut), QString::fromLatin1(p.icon));
    }
    m_rail->addPreferences(tr("Preferences"), QStringLiteral("settings"));
    rootLayout->addWidget(m_rail);

    // ---- Right column (workspace + full-page Settings stack) ----
    m_workspaceArea = new QWidget;
    auto *rightColumn = new QVBoxLayout(m_workspaceArea);
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->setSpacing(0);

    // Header
    m_header = new StudioHeader;
    rightColumn->addWidget(m_header);

    // Document tab bar (above the formatting ribbon, matching macOS ContentView)
    m_tabStrip = new QWidget;
    m_tabStrip->setObjectName(QStringLiteral("documentTabStrip"));
    m_tabStrip->setFixedHeight(Studio::Metrics::tabHeight);
    auto *tabStripLayout = new QHBoxLayout(m_tabStrip);
    tabStripLayout->setContentsMargins(0, 0, Studio::Spacing::control, 0);
    tabStripLayout->setSpacing(0);

    m_tabBar = new QTabBar;
    m_tabBar->setObjectName(QStringLiteral("documentTabBar"));
    m_tabBar->setDocumentMode(true);
    m_tabBar->setMovable(true);
    m_tabBar->setExpanding(false);
    m_tabBar->setDrawBase(false);
    m_tabBar->setUsesScrollButtons(true);
    tabStripLayout->addWidget(m_tabBar, 1);

    m_addTabButton = new QToolButton;
    m_addTabButton->setObjectName(QStringLiteral("tabAdd"));
    m_addTabButton->setIcon(Studio::secondaryIcon(QStringLiteral("plus"), 14));
    m_addTabButton->setIconSize(QSize(14, 14));
    m_addTabButton->setFixedSize(28, 28);
    m_addTabButton->setFocusPolicy(Qt::NoFocus);
    m_addTabButton->setToolTip(tr("New Document"));
    tabStripLayout->addWidget(m_addTabButton, 0, Qt::AlignVCenter);
    rightColumn->addWidget(m_tabStrip);

    // Ribbon
    m_ribbon = new StudioRibbon;
    rightColumn->addWidget(m_ribbon);

    // Middle: panes + tabs, with a draggable divider between them
    // (macOS StudioResizeHandle; the splitter handle is the Qt native equivalent).
    m_panes = new QStackedWidget;
    m_panes->setMinimumWidth(Studio::Metrics::paneMinWidth);
    m_panes->setMaximumWidth(Studio::Metrics::paneMaxWidth);

    m_documentsPane = new DocumentsPane;
    m_workspacePane = new WorkspacePane;
    m_contentsPane = new ContentsPane;
    m_searchPane = new SearchPane;
    m_panes->addWidget(m_documentsPane); // 0
    m_panes->addWidget(m_workspacePane); // 1
    m_panes->addWidget(m_contentsPane);  // 2
    m_panes->addWidget(m_searchPane);     // 3
    m_assistantPane = new AssistantPane(&m_aiSettings);
    m_panes->addWidget(m_assistantPane); // 4
    m_documentPane = new DocumentPane;
    m_panes->addWidget(m_documentPane); // 5
    m_panes->hide();

    m_editorStack = new QStackedWidget;
    m_editorStack->setObjectName(QStringLiteral("editorStack"));
    m_editorStack->setContentsMargins(0, 0, 0, 0);

    m_splitter = new QSplitter(Qt::Horizontal);
    m_splitter->addWidget(m_panes);
    // Notices push the page down without moving the panes.
    auto *editorColumn = new QWidget;
    auto *editorLayout = new QVBoxLayout(editorColumn);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);
    m_lockBanner = new Studio::Banner({}, tr("Stop"), Studio::ActionButton::Secondary, QStringLiteral("player-stop"));
    m_lockBanner->setObjectName(QStringLiteral("lockBanner"));
    m_lockBanner->setText(tr("The assistant is editing. The document is read-only until it finishes."));
    m_lockBanner->hide();
    editorLayout->addWidget(m_lockBanner);
    m_usageBanner = new Studio::Banner(QStringLiteral("database"), tr("Manage Storage"), Studio::ActionButton::Primary);
    m_usageBanner->setObjectName(QStringLiteral("usageBanner"));
    m_usageBanner->setDismissible(tr("Dismiss"));
    m_usageBanner->hide();
    editorLayout->addWidget(m_usageBanner);
    m_imageBanner = new Studio::Banner(QStringLiteral("photo"), tr("Load Images"), Studio::ActionButton::Primary);
    m_imageBanner->setObjectName(QStringLiteral("imageBanner"));
    m_imageBanner->setDismissible(tr("Keep images blocked"));
    m_imageBanner->hide();
    editorLayout->addWidget(m_imageBanner);
    editorLayout->addWidget(m_editorStack, 1);
    m_splitter->addWidget(editorColumn);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(1);
    m_splitter->setStyleSheet(
        QStringLiteral("QSplitter::handle { background-color: %1; }"
                       "QSplitter::handle:hover { background-color: %2; }")
            .arg(Studio::currentPalette().lineStrong.name(),
                 Studio::currentPalette().accent.name()));
    rightColumn->addWidget(m_splitter, 1);

    // Status bar
    m_statusBar = new StudioStatusBar;
    rightColumn->addWidget(m_statusBar);

    // Full-page Settings view (matching macOS AppPreferencesView)
    m_preferencesView = new Studio::PreferencesView(
        &m_aiSettings, {[this] { return openDocumentData(); },
                        [this](bool includingCheckpoints) { return clearAssistantHistory(includingCheckpoints); }});
    m_mainStack = new QStackedWidget;
    m_mainStack->setObjectName(QStringLiteral("mainStack"));
    m_mainStack->addWidget(m_workspaceArea);   // 0
    m_mainStack->addWidget(m_preferencesView); // 1
    m_mainStack->setCurrentWidget(m_workspaceArea);

    rootLayout->addWidget(m_mainStack, 1);
    setCentralWidget(central);

    applyAssistantAvailability();

    // ---- Signal wiring ----
    connect(m_rail, &StudioRail::paneSelected, this, &MainWindow::showPane);
    connect(m_rail, &StudioRail::preferencesRequested, this, [this] {
        if (m_mainStack->currentWidget() == m_preferencesView)
            hidePreferences();
        else
            showPreferences(Studio::PreferencesCategory::General);
    });
    connect(m_preferencesView, &Studio::PreferencesView::closeRequested, this,
            [this] { hidePreferences(); });
    connect(m_preferencesView, &Studio::PreferencesView::themeChanged, this,
            &MainWindow::applyTheme);
    connect(m_preferencesView, &Studio::PreferencesView::documentDefaultsChanged, this,
            [this] {
                for (DocumentTab *tab : tabs())
                    tab->adoptDefaults();
            });
    connect(m_preferencesView, &Studio::PreferencesView::terminalCursorChanged, this, [this] {
        for (DocumentTab *tab : tabs())
            tab->applyCaretWidth();
    });
    connect(m_preferencesView, &Studio::PreferencesView::spellingChanged, this,
            [] { SpellChecker::instance()->reload(); });
    connect(m_preferencesView, &Studio::PreferencesView::aiFoldersChanged, m_workspacePane,
            &WorkspacePane::applyHiddenFiles);
    const auto stopAssistant = [this] {
        for (ai::Workspace *workspace : std::as_const(m_workspaces))
            workspace->stop();
    };
    connect(m_preferencesView, &Studio::PreferencesView::stopRequested, this, stopAssistant);
    connect(&m_aiSettings, &ai::Settings::changed, this, [this, stopAssistant] {
        if (!m_aiSettings.isEnabled())
            stopAssistant();
        applyAssistantAvailability();
    });
    connect(m_preferencesView, &Studio::PreferencesView::clearRecentsRequested, this, [this] {
        for (const QString &path : m_recents.documents())
            m_recents.remove(path);
        QSettings().remove(kLastDocument);
        updateDocumentsPane();
    });
    connect(m_preferencesView, &Studio::PreferencesView::clearWorkspacesRequested, this, [this] {
        QSettings().remove(QStringLiteral("workspace/saved"));
        m_workspacePane->refreshTheme();
    });
    connect(m_assistantPane, &AssistantPane::settingsRequested, this,
            [this] { showPreferences(Studio::PreferencesCategory::Assistant); });
    connect(m_addTabButton, &QToolButton::clicked, this, &MainWindow::newDocument);
    connect(m_tabBar, &QTabBar::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabBar, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (QWidget *w = m_editorStack->widget(from)) {
            m_editorStack->removeWidget(w);
            m_editorStack->insertWidget(to, w);
            m_editorStack->setCurrentIndex(m_tabBar->currentIndex());
            updateDocumentsPane();
        }
    });
    connect(m_tabBar, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < m_editorStack->count())
            m_editorStack->setCurrentIndex(index);
        refreshTitles();
        updateChrome();
    });

    // Pane headers close the pane column like the rail toggle does.
    for (StudioPane *pane : {static_cast<StudioPane *>(m_documentsPane),
                             static_cast<StudioPane *>(m_workspacePane),
                             static_cast<StudioPane *>(m_contentsPane),
                             static_cast<StudioPane *>(m_searchPane),
                             static_cast<StudioPane *>(m_assistantPane),
                             static_cast<StudioPane *>(m_documentPane)})
        connect(pane, &StudioPane::closeRequested, this, &MainWindow::closeActivePane);

    connect(m_documentsPane, &DocumentsPane::tabActivated, this,
            [this](int index) { m_tabBar->setCurrentIndex(index); });
    connect(m_documentsPane, &DocumentsPane::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_documentsPane, &DocumentsPane::recentActivated, this, &MainWindow::openPath);
    connect(m_documentsPane, &DocumentsPane::recentRemoveRequested, this,
            [this](const QString &path) { m_recents.remove(path); });
    connect(&m_recents, &RecentsStore::changed, this, &MainWindow::updateDocumentsPane);

    connect(m_contentsPane, &ContentsPane::navigateRequested, this, [this](int pos) {
        if (auto *tab = currentTab()) {
            QTextCursor cursor(tab->document());
            cursor.setPosition(pos);
            tab->setTextCursor(cursor);
            tab->ensureCursorVisible(); // macOS scrollRangeToVisible
            tab->setFocus();
        }
    });

    connect(m_searchPane, &SearchPane::navigateRequested, this, [this](int pos, int length) {
        if (auto *tab = currentTab()) {
            QTextCursor cursor(tab->document());
            cursor.setPosition(pos);
            cursor.setPosition(pos + length, QTextCursor::KeepAnchor);
            tab->setTextCursor(cursor);
            tab->ensureCursorVisible();
            tab->setFocus();
        }
    });

    connectWorkspacePane();

    connect(m_header, &StudioHeader::saveRequested, this, [this] {
        if (auto *tab = currentTab()) saveTab(tab);
    });
    connect(m_header, &StudioHeader::focusModeRequested, this,
            [this] { setFocusMode(!m_focusMode); });
    connect(m_header, &StudioHeader::exportRequested, this,
            [this] { m_exportMenu->popup(QCursor::pos()); });
    connect(m_header, &StudioHeader::folderClicked, this, [this] { showPane(1); });
    connect(m_header, &StudioHeader::renameRequested, this, [this] { renameDocument(m_header->titleWidget()); });
    connect(m_statusBar, &StudioStatusBar::statisticsClicked, this, [this] { showPane(kDocumentPane); });
    connect(m_statusBar, &StudioStatusBar::statisticsChanged, m_documentPane, &DocumentPane::setStatistics);
    connect(m_documentPane, &DocumentPane::renameRequested, this, &MainWindow::renameDocument);
    connect(m_documentPane, &DocumentPane::saveRequested, this, [this] {
        if (auto *tab = currentTab())
            saveTab(tab);
    });

    connect(m_ribbon, &StudioRibbon::formatRequested, this, &MainWindow::applyFormatCommand);

    connect(m_statusBar, &StudioStatusBar::zoomInRequested, this, [this] { stepZoom(0.1); });
    connect(m_statusBar, &StudioStatusBar::zoomOutRequested, this, [this] { stepZoom(-0.1); });
    connect(m_statusBar, &StudioStatusBar::zoomFitRequested, this, [this] {
        if (auto *tab = currentTab())
            tab->setFitWidth();
    });
    connect(m_statusBar, &StudioStatusBar::zoomLevelRequested, this, [this](qreal zoom) {
        if (auto *tab = currentTab())
            tab->setFixedZoom(zoom);
    });
    connect(m_statusBar, &StudioStatusBar::sourceModeToggled, this, [this] {
        if (auto *tab = currentTab())
            tab->toggleSourceMode();
    });

    connect(m_lockBanner, &Studio::Banner::actionRequested, this, [this] {
        if (ai::Workspace *workspace = m_workspaces.value(currentTab()))
            workspace->stop();
    });
    connect(m_imageBanner, &Studio::Banner::actionRequested, this, [this] {
        if (auto *tab = currentTab())
            tab->loadRemoteImages();
    });
    connect(m_imageBanner, &Studio::Banner::dismissed, this, [this] {
        if (auto *tab = currentTab())
            tab->dismissRemoteImages();
    });
    connect(m_statusBar, &StudioStatusBar::imageRetryRequested, this, [this] {
        if (auto *tab = currentTab())
            tab->images().retryFailed();
    });
    connect(m_usageBanner, &Studio::Banner::dismissed, m_usageBanner, &QWidget::hide);
    connect(m_usageBanner, &Studio::Banner::actionRequested, this, [this] {
        m_usageBanner->hide();
        showPreferences(Studio::PreferencesCategory::Storage);
    });
    m_recoveryTimer = new QTimer(this);
    m_recoveryTimer->setInterval(kRecoveryIntervalMs);
    connect(m_recoveryTimer, &QTimer::timeout, this, &MainWindow::saveRecoveryDrafts);
    m_recoveryTimer->start();

    buildMenus();
    restoreGeometry(QSettings().value("window/geometry").toByteArray());
    if (!m_splitter->restoreState(QSettings().value("window/splitter").toByteArray()))
        m_splitter->setSizes({Studio::Metrics::paneDefaultWidth, 900});
    newDocument();

    // Restore the open pane (macOS StudioActivePane); first run starts closed.
    const int activePane = QSettings().value(QStringLiteral("window/activePane"), -1).toInt();
    if (activePane >= 0 && activePane < m_panes->count())
        showPane(activePane);
}

void MainWindow::renameDocument(QWidget *anchor)
{
    DocumentTab *tab = currentTab();
    if (!tab)
        return;
    if (tab->filePath().isEmpty()) {
        saveTabAs(tab);
        return;
    }
    if (tab->isLocked()) // the assistant is writing in it
        return;
    auto *popover = new Studio::RenamePopover(anchor, tab->filePath());
    connect(popover, &Studio::RenamePopover::renameRequested, tab, [this, tab](const QString &name) {
        renameFile(tab->filePath(), name);
    });
    popover->openBelow();
}

// Everything that names a document goes along: tabs, what is kept about it,
// the recent documents and the one to come back to.
void MainWindow::follow(const files::Move &move)
{
    if (!move.changesPlace())
        return;
    QSet<QString> open;
    for (const DocumentTab *tab : tabs())
        open << tab->filePath();
    files::followMove(move, open);
    for (DocumentTab *tab : tabs())
        tab->follow(move);
    m_recents.follow(move);
    QSettings settings;
    if (const auto path = move.newPath(settings.value(kLastDocument).toString()))
        settings.setValue(kLastDocument, *path);
    m_workspacePane->index()->refresh();
    updateChrome();
}

void MainWindow::exportDocument(Export::Format format)
{
    DocumentTab *tab = currentTab();
    if (!tab)
        return;
    if (tab->filePath().isEmpty()) {
        const auto choice = QMessageBox::question(
            this, tr("Save before exporting?"),
            tr("Save this document before exporting it."),
            QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save);
        if (choice != QMessageBox::Save || !saveTab(tab))
            return;
    }
    const QFileInfo source(tab->filePath());
    const QString extension = Export::suffix(format);

    QFileDialog dialog(this, tr("Export"), source.absolutePath(), QStringLiteral("*.") + extension);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(extension);
    dialog.selectFile(source.completeBaseName() + QLatin1Char('.') + extension);
    Studio::showHiddenFilesIfWanted(dialog);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return;

    QString error;
    if (!Export::write(md::parseDocument(tab->markdown()), format, dialog.selectedFiles().first(), &error,
                       tab->preferences(), &tab->images()))
        QMessageBox::warning(this, tr("Export failed"), error);
}

void MainWindow::printDocument()
{
    DocumentTab *tab = currentTab();
    if (!tab)
        return;
    QPrinter printer;
    printer.setResolution(96);
    printer.setPageSize(Export::pageSize(tab->preferences()));
    printer.setFullPage(true);
    QPrintDialog dialog(&printer, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (!Export::paintPages(md::parseDocument(tab->markdown()), printer, tab->preferences(), &tab->images()))
        QMessageBox::warning(this, tr("Print failed"), tr("Unable to print the document."));
}

void MainWindow::buildMenus()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New"), QKeySequence::New, this, &MainWindow::newDocument);
    file->addAction(tr("&Open…"), QKeySequence::Open, this, &MainWindow::openDocument);
    m_quickOpenAction = file->addAction(tr("Open &Quickly…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), this,
                                        [this] { showQuickOpen(); });
    updateQuickOpenAction();
    file->addSeparator();
    file->addAction(tr("&Save"), QKeySequence::Save, this, [this] {
        if (auto *tab = currentTab()) saveTab(tab);
    });
    file->addAction(tr("Save &As…"), QKeySequence::SaveAs, this, [this] {
        if (auto *tab = currentTab()) saveTabAs(tab);
    });
    file->addSeparator();
    m_exportMenu = file->addMenu(tr("&Export"));
    m_exportMenu->addAction(tr("Export as Word (.docx)…"), this,
                            [this] { exportDocument(Export::Format::Word); });
    m_exportMenu->addAction(tr("Export as Plain Text (.txt)…"), this,
                            [this] { exportDocument(Export::Format::PlainText); });
    m_exportMenu->addAction(tr("Export as PDF (.pdf)…"), this,
                            [this] { exportDocument(Export::Format::Pdf); });
    file->addAction(tr("&Print…"), QKeySequence::Print, this, &MainWindow::printDocument);
    file->addSeparator();
    file->addAction(tr("&Close Tab"), QKeySequence::Close, this, [this] {
        if (m_tabBar->currentIndex() >= 0) closeTab(m_tabBar->currentIndex());
    });
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(tr("&Undo"), QKeySequence::Undo, this, [this] {
        if (auto *t = currentTab()) t->undo();
    });
    edit->addAction(tr("&Redo"), QKeySequence::Redo, this, [this] {
        if (auto *t = currentTab()) t->redo();
    });
    edit->addSeparator();
    // Clipboard commands. The keys themselves are routed in
    // DocumentTab::keyPressEvent (focus-scoped, so pane fields keep their
    // own cut/copy/paste); these menu items invoke the same handlers.
    edit->addAction(tr("Cu&t"), this, [this] {
        if (auto *t = currentTab()) {
            if (t->isSourceMode()) {
                t->cut();
                return;
            }
            Editing::handleCutKey(t, &t->cellRect());
            t->clearCellRect();
        }
    });
    edit->addAction(tr("&Copy"), this, [this] {
        if (auto *t = currentTab()) {
            if (t->isSourceMode()) {
                t->copy();
                return;
            }
            Editing::handleCopyKey(t, &t->cellRect());
        }
    });
    edit->addAction(tr("&Paste"), this, [this] {
        if (auto *t = currentTab()) {
            if (t->isSourceMode()) {
                t->paste();
                return;
            }
            if (!Editing::handlePasteKey(t))
                t->paste();
        }
    });
    edit->addSeparator();
    edit->addAction(tr("&Find…"), QKeySequence::Find, this, [this] { find(false); });
    edit->addAction(tr("Find and R&eplace…"), QKeySequence(QStringLiteral("Ctrl+H")), this, [this] { find(true); });

    // ---- Format menu with keyboard shortcuts ----
    QMenu *format = menuBar()->addMenu(tr("F&ormat"));
    auto *boldAction = format->addAction(tr("&Bold"), this, [this] {
        applyFormatCommand(QStringLiteral("bold"));
    });
    boldAction->setShortcut(QKeySequence::Bold);
    auto *italicAction = format->addAction(tr("&Italic"), this, [this] {
        applyFormatCommand(QStringLiteral("italic"));
    });
    italicAction->setShortcut(QKeySequence::Italic);
    auto *underlineAction = format->addAction(tr("&Underline"), this, [this] {
        applyFormatCommand(QStringLiteral("underline"));
    });
    underlineAction->setShortcut(QKeySequence::Underline);
    auto *strikeAction = format->addAction(tr("&Strikethrough"), this, [this] {
        applyFormatCommand(QStringLiteral("strike"));
    });
    strikeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    format->addAction(tr("&Highlight"), this, [this] {
        applyFormatCommand(QStringLiteral("highlight"));
    });
    format->addSeparator();
    auto *codeAction = format->addAction(tr("Inline &Code"), this, [this] {
        applyFormatCommand(QStringLiteral("code"));
    });
    codeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
    auto *linkAction = format->addAction(tr("Insert &Link…"), this, [this] {
        applyFormatCommand(QStringLiteral("link"));
    });
    linkAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+K")));
    format->addSeparator();
    for (int level = 1; level <= 6; ++level) {
        auto *a = format->addAction(tr("Heading %1").arg(level), this, [this, level] {
            applyFormatCommand(QStringLiteral("heading:%1").arg(level));
        });
        a->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+%1").arg(level)));
    }
    auto *bodyAction = format->addAction(tr("Body Text"), this, [this] {
        applyFormatCommand(QStringLiteral("heading:0"));
    });
    bodyAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+0")));
    format->addSeparator();
    format->addAction(tr("I&ndent"), this, [this] { applyFormatCommand(QStringLiteral("indent")); });
    format->addAction(tr("&Outdent"), this, [this] { applyFormatCommand(QStringLiteral("outdent")); });
    format->addSeparator();
    format->addAction(tr("Insert &Divider"), this, [this] {
        applyFormatCommand(QStringLiteral("divider"));
    });
    format->addAction(tr("Insert &Table…"), this, [this] {
        applyFormatCommand(QStringLiteral("table"));
    });
    format->addAction(tr("Insert &Image…"), this, [this] {
        applyFormatCommand(QStringLiteral("image"));
    });
    format->addAction(tr("Insert Image from &URL…"), this, [this] {
        applyFormatCommand(QStringLiteral("image-url"));
    });
    format->addAction(tr("Insert Table of Co&ntents"), this, [this] {
        applyFormatCommand(QStringLiteral("contents"));
    });
    format->addAction(tr("Insert Line Brea&k"), this, [this] {
        applyFormatCommand(QStringLiteral("line-break"));
    });

    QMenu *view = menuBar()->addMenu(tr("&View"));
    view->addAction(tr("Focus Mode"), QKeySequence(QStringLiteral("Ctrl+Shift+F")), this,
                    [this] { setFocusMode(!m_focusMode); });
    view->addSeparator();
    QAction *zoomInAction = view->addAction(tr("Zoom In"), this, [this] { stepZoom(0.1); });
    zoomInAction->setShortcuts({QKeySequence(QStringLiteral("Ctrl+=")),
                                QKeySequence(QStringLiteral("Ctrl++"))});
    view->addAction(tr("Zoom Out"), QKeySequence(QStringLiteral("Ctrl+-")), this,
                    [this] { stepZoom(-0.1); });
    view->addAction(tr("Fit Width"), QKeySequence(QStringLiteral("Ctrl+0")), this, [this] {
        if (auto *tab = currentTab())
            tab->setFitWidth();
    });
    view->addSeparator();
    // Pane toggles, ⌘1-6 on macOS; Ctrl+1-6 here.
    const struct { const char *title; const char *shortcut; } paneItems[] = {
        {QT_TR_NOOP("Documents"), "Ctrl+1"},
        {QT_TR_NOOP("Workspace"), "Ctrl+2"},
        {QT_TR_NOOP("Contents"), "Ctrl+3"},
        {QT_TR_NOOP("Search"), "Ctrl+4"},
        {QT_TR_NOOP("Writing assistant"), "Ctrl+5"},
        {QT_TR_NOOP("Document"), "Ctrl+6"},
    };
    for (int i = 0; i < int(std::size(m_paneActions)); ++i) {
        m_paneActions[i] = view->addAction(tr(paneItems[i].title), this, [this, i] {
            togglePane(i);
        });
        m_paneActions[i]->setCheckable(true);
        m_paneActions[i]->setShortcut(QKeySequence(QString::fromLatin1(paneItems[i].shortcut)));
    }
}

void MainWindow::stepZoom(qreal delta)
{
    if (auto *tab = currentTab())
        tab->setFixedZoom(tab->zoom() + delta);
}

void MainWindow::setFocusMode(bool active)
{
    m_focusMode = active;
    // Focus mode hides the ribbon, rail and panes; leaving it restores the
    // pane that was open.
    if (active) {
        m_paneBeforeFocus = m_panes->isVisible() ? m_panes->currentIndex() : -1;
        showPane(-1);
    }
    m_header->setFocusMode(active);
    m_statusBar->setFocusMode(active);
    m_tabStrip->setVisible(!active);
    m_ribbon->setVisible(!active);
    m_rail->setVisible(!active);
    if (!active && m_paneBeforeFocus >= 0)
        showPane(m_paneBeforeFocus);
    for (int i = 0; i < m_editorStack->count(); ++i) {
        auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(i));
        if (auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr) {
            tab->setFocusMode(active);
            surface->update();
        }
    }
    updateChrome();
}

MainWindow::~MainWindow()
{
    m_assistantPane->setWorkspace(nullptr);
    // They use the settings, which go before the child widgets do.
    qDeleteAll(std::exchange(m_workspaces, {}));
}

DocumentTab *MainWindow::currentTab() const
{
    auto *surface = qobject_cast<EditorSurface *>(m_editorStack->currentWidget());
    return surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
}

DocumentTab *MainWindow::newTab()
{
    auto *tab = new DocumentTab;
    tab->setFocusMode(m_focusMode);
    connect(tab, &DocumentTab::zoomChanged, this, [this, tab] {
        if (tab == currentTab())
            m_statusBar->setZoom(tab->zoom(), tab->fitsWidth());
    });
    connect(tab, &DocumentTab::imageStatusChanged, this, [this, tab] {
        if (tab == currentTab())
            updateImageNotices();
    });
    connect(tab, &DocumentTab::titleChanged, this, &MainWindow::refreshTitles);
    connect(tab, &DocumentTab::linkActivated, this, [this, tab](const QString &address) { followLink(tab, address); });
    // Tab-level forwards: observers must not bind to a specific
    // QTextDocument, which swaps when source mode toggles.
    connect(tab, &DocumentTab::modifiedStateChanged, this, [this, tab] {
        if (tab->isDirty() && m_previewTab == tab)
            m_previewTab.clear();
        updateChrome();
    });
    connect(tab, &DocumentTab::lockedChanged, this, &MainWindow::updateChrome);
    connect(tab, &DocumentTab::undoRedoAvailabilityChanged, this, [this] {
        m_ribbon->refreshState();
    });
    connect(tab, &DocumentTab::modeChanged, this, [this] {
        // Re-point pane content at the active representation (setDocument
        // early-returns on the same tab, so reset through nullptr first).
        m_contentsPane->setDocument(nullptr);
        m_searchPane->setDocument(nullptr);
        updateChrome();
    });
    connect(tab, &QTextEdit::cursorPositionChanged, this, [this] {
        m_ribbon->refreshState();
    });

    auto *workspace = new ai::Workspace(&m_aiSettings, tab);
    m_workspaces.insert(tab, workspace);
    connect(workspace, &ai::Workspace::workingChanged, this, &MainWindow::assistantWorkChanged);
    tab->setAssistantAvailable(m_aiSettings.isEnabled());
    connect(tab, &DocumentTab::assistantRequested, this, [this](const QString &instruction) {
        showPane(kAssistantPane);
        m_assistantPane->send(instruction);
    });

    // Wrap the tab in an EditorSurface for the page/canvas metaphor.
    auto *surface = new EditorSurface;
    surface->setEditor(tab);
    const int idx = m_editorStack->addWidget(surface);
    m_tabBar->insertTab(idx, tab->title());
    m_tabBar->setCurrentIndex(idx);
    m_editorStack->setCurrentIndex(idx);
    auto *close = new QToolButton;
    close->setObjectName(QStringLiteral("tabClose"));
    close->setIcon(Studio::secondaryIcon(QStringLiteral("close"), 12));
    close->setIconSize(QSize(12, 12));
    close->setFocusPolicy(Qt::NoFocus);
    close->setToolTip(tr("Close"));
    connect(close, &QToolButton::clicked, this,
            [this, surface] { closeTab(m_editorStack->indexOf(surface)); });
    m_tabBar->setTabButton(idx, QTabBar::RightSide, close);
    tab->setFocus();
    updateChrome();
    return tab;
}

void MainWindow::newDocument()
{
    hidePreferences();
    newTab();
}

void MainWindow::openDocument()
{
    QFileDialog dialog(this, tr("Open Markdown"), QString(),
                       tr("Markdown (*.md *.markdown *.txt);;All files (*)"));
    dialog.setFileMode(QFileDialog::ExistingFiles);
    Studio::showHiddenFilesIfWanted(dialog);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QStringList paths = dialog.selectedFiles();
    for (const QString &path : paths)
        openPath(path);
}

DocumentTab *MainWindow::tabFor(const QString &path) const
{
    const QString wanted = storage::identity::canonicalPath(path);
    for (DocumentTab *tab : tabs()) {
        if (!tab->filePath().isEmpty() && storage::identity::canonicalPath(tab->filePath()) == wanted)
            return tab;
    }
    return nullptr;
}

DocumentTab *MainWindow::emptyTab()
{
    DocumentTab *tab = currentTab();
    return tab && tab->filePath().isEmpty() && !tab->isDirty() ? tab : newTab();
}

bool MainWindow::loadInto(DocumentTab *tab, const QString &path)
{
    const storage::RecoveryStore store;
    std::optional<storage::RecoveryDraft> draft = store.draft(path, {});
    if (draft) {
        const bool recover = ask(this, tr("Recover unsaved changes?"),
                                 tr("“%1” has unsaved changes from the last time it was open.")
                                     .arg(QFileInfo(path).fileName()),
                                 tr("Recover"), tr("Discard"));
        if (!recover) {
            store.remove(path, {});
            draft.reset();
        }
    }
    QString error;
    if (!tab->load(path, &error, draft ? &*draft : nullptr)) {
        QMessageBox::warning(this, tr("Couldn't open file"), error);
        return false;
    }
    m_recents.note(path);
    QSettings().setValue(kLastDocument, path);
    return true;
}

void MainWindow::openPath(const QString &path)
{
    hidePreferences();
    if (DocumentTab *existing = tabFor(path)) {
        if (m_previewTab == existing)
            m_previewTab.clear();
        m_tabBar->setCurrentIndex(int(tabs().indexOf(existing)));
        return;
    }
    const int before = m_editorStack->count();
    DocumentTab *tab = emptyTab();
    if (!loadInto(tab, path) && m_editorStack->count() > before)
        closeTab(int(tabs().indexOf(tab)));
    else if (m_previewTab == tab)
        m_previewTab.clear();
    updateChrome();
}

void MainWindow::previewPath(const QString &path)
{
    hidePreferences();
    if (DocumentTab *existing = tabFor(path)) {
        m_tabBar->setCurrentIndex(int(tabs().indexOf(existing)));
        return;
    }
    const int before = m_editorStack->count();
    DocumentTab *tab = m_previewTab;
    if (tab && !tab->isDirty())
        m_tabBar->setCurrentIndex(int(tabs().indexOf(tab)));
    else
        tab = emptyTab();
    if (loadInto(tab, path))
        m_previewTab = tab;
    else if (m_editorStack->count() > before)
        closeTab(int(tabs().indexOf(tab)));
    updateChrome();
}

void MainWindow::startSession(const QStringList &paths)
{
    recoverUntitledDocuments();
    for (const QString &path : paths)
        openPath(path);
    if (paths.isEmpty() && AppPreferences::resumeSession.isOn() && tabs().size() == 1
        && currentTab()->filePath().isEmpty() && !currentTab()->isDirty()) {
        const QString last = QSettings().value(kLastDocument).toString();
        if (!last.isEmpty() && QFileInfo(last).isFile())
            openPath(last);
    }
    m_remembersDocument = true;
    rememberDocument();
    runMaintenance();
}

// The document to come back to: the one in front, or else the one already
// noted for as long as it stays open.
void MainWindow::rememberDocument()
{
    const DocumentTab *tab = currentTab();
    if (!m_remembersDocument || !tab)
        return;
    if (!tab->filePath().isEmpty())
        QSettings().setValue(kLastDocument, tab->filePath());
    else if (!tabFor(QSettings().value(kLastDocument).toString()))
        QSettings().remove(kLastDocument);
}

void MainWindow::openFromLaunch(const QStringList &paths, const QByteArray &activationToken)
{
    if (!activationToken.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", activationToken);
    if (isMinimized())
        showNormal();
    raise();
    activateWindow();
    for (const QString &path : paths)
        openPath(path);
}

void MainWindow::recoverUntitledDocuments()
{
    const storage::RecoveryStore store;
    const QList<storage::RecoveryDraft> drafts = store.untitledDrafts();
    if (drafts.isEmpty())
        return;
    const bool recover = ask(
        this, drafts.size() == 1 ? tr("Recover unsaved document?") : tr("Recover %1 unsaved documents?").arg(drafts.size()),
        drafts.size() == 1 ? tr("Downword closed before an untitled document was saved.")
                           : tr("Downword closed before some untitled documents were saved."),
        tr("Recover"), tr("Discard"));
    // Oldest first, which leaves the newest in front.
    for (auto draft = drafts.crbegin(); draft != drafts.crend(); ++draft) {
        if (recover)
            emptyTab()->recover(*draft);
        else
            store.remove({}, draft->documentId);
    }
    updateChrome();
}

void MainWindow::saveRecoveryDrafts()
{
    QString problem;
    for (DocumentTab *tab : tabs()) {
        QString error;
        if (!tab->saveRecoveryDraft(&error))
            problem = tr("Unsaved changes couldn’t be backed up: %1").arg(error);
    }
    m_statusBar->setProblem(problem.isEmpty() ? QString() : tr("Recovery unavailable"), problem);
}

void MainWindow::runMaintenance()
{
    const auto preferences = storage::CleanupPreferences::load();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const bool due = !preferences.lastSweep.isValid() || preferences.lastSweep.secsTo(now) >= 24 * 60 * 60
        || preferences.lastSweep > now;
    const bool hint = !QSettings().value(kUsageHintSeen).toBool();
    if (!due && !hint)
        return;
    storage::MaintenanceContext context = openDocumentData();
    context.retentionCutoff = preferences.cutoff();
    context.deletesDataForMissingFiles = preferences.deletesDataForMissingFiles;
    m_worker.start([this, context, due, hint] {
        const bool swept = due && !storage::runMaintenance(context).hadFailures;
        const qint64 total = hint ? storage::measureUsage().total() : 0;
        QMetaObject::invokeMethod(this, [this, swept, total] {
            if (swept)
                storage::CleanupPreferences::noteSweep();
            if (total < kUsageHintBytes)
                return;
            QSettings().setValue(kUsageHintSeen, true);
            m_usageBanner->setText(
                tr("Downword is storing %1 of chats, restore points and settings for your documents.")
                    .arg(Studio::formattedBytes(total)));
            m_usageBanner->show();
        }, Qt::QueuedConnection);
    });
}

bool MainWindow::saveTab(DocumentTab *tab)
{
    if (tab->filePath().isEmpty())
        return saveTabAs(tab);
    if (tab->changedOnDisk()) {
        QMessageBox box(QMessageBox::Warning, tr("The document changed on disk"), tr("The document changed on disk"),
                        QMessageBox::Cancel, this);
        box.setInformativeText(tr("“%1” was changed or removed by another app. Saving now will overwrite that change.")
                                   .arg(QFileInfo(tab->filePath()).fileName()));
        QPushButton *overwrite = box.addButton(tr("Save Anyway"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != overwrite)
            return false;
    }
    QString error;
    if (tab->save(&error)) {
        if (m_previewTab == tab)
            m_previewTab.clear();
        updateChrome();
        return true;
    }
    QMessageBox::warning(this, tr("Couldn't save file"), error);
    return false;
}

bool MainWindow::saveTabAs(DocumentTab *tab)
{
    const QFileInfo current(tab->filePath());
    QFileDialog dialog(this, tr("Save Markdown"),
                       tab->filePath().isEmpty() ? QString() : current.absolutePath(), tr("Markdown (*.md)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("md"));
    if (!tab->filePath().isEmpty())
        dialog.selectFile(current.fileName());
    Studio::showHiddenFilesIfWanted(dialog);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return false;
    const QString path = dialog.selectedFiles().first();
    QString error;
    if (tab->saveAs(path, &error)) {
        if (m_previewTab == tab)
            m_previewTab.clear();
        m_recents.note(path);
        QSettings().setValue(kLastDocument, path);
        updateChrome();
        return true;
    }
    QMessageBox::warning(this, tr("Couldn't save file"), error);
    return false;
}

QList<DocumentTab *> MainWindow::tabs() const
{
    QList<DocumentTab *> out;
    for (int i = 0; i < m_editorStack->count(); ++i) {
        auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(i));
        if (auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr)
            out << tab;
    }
    return out;
}

void MainWindow::applyTheme()
{
    if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance()))
        Studio::applyTo(app);
    const Studio::Palette p = Studio::currentPalette();
    if (m_quickOpen)
        m_quickOpen->dismiss();
    m_rail->refreshTheme();
    m_header->refreshTheme();
    m_ribbon->refreshTheme();
    m_statusBar->refreshTheme();
    m_addTabButton->setIcon(Studio::secondaryIcon(QStringLiteral("plus"), 14));
    for (int i = 0; i < m_tabBar->count(); ++i) {
        if (auto *close = qobject_cast<QToolButton *>(m_tabBar->tabButton(i, QTabBar::RightSide)))
            close->setIcon(Studio::secondaryIcon(QStringLiteral("close"), 12));
    }
    m_splitter->setStyleSheet(
        QStringLiteral("QSplitter::handle { background-color: %1; }"
                       "QSplitter::handle:hover { background-color: %2; }")
            .arg(p.lineStrong.name(), p.accent.name()));
    m_documentsPane->refreshTheme();
    m_workspacePane->refreshTheme();
    m_contentsPane->refreshTheme();
    m_searchPane->refreshTheme();
    m_assistantPane->refreshTheme();
    m_documentPane->refreshTheme();
    if (m_preferencesView)
        m_preferencesView->refreshTheme();
    for (int i = 0; i < m_editorStack->count(); ++i) {
        auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(i));
        if (auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr)
            tab->refreshTheme();
        if (surface)
            surface->update();
    }
    update();
}

void MainWindow::showPreferences(Studio::PreferencesCategory category)
{
    if (m_mainStack->currentWidget() == m_preferencesView)
        return;
    m_preferencesView->open(category);
    m_mainStack->setCurrentWidget(m_preferencesView);
    m_rail->setPreferencesOpen(true);
    m_preferencesView->setFocus();
}

void MainWindow::hidePreferences(std::function<void()> then)
{
    if (m_mainStack->currentWidget() != m_preferencesView) {
        if (then)
            then();
        return;
    }
    m_preferencesView->leave([this, then = std::move(then)] {
        m_mainStack->setCurrentWidget(m_workspaceArea);
        m_rail->setPreferencesOpen(false);
        if (auto *tab = currentTab())
            tab->setFocus();
        if (then)
            then();
    });
}

storage::MaintenanceContext MainWindow::openDocumentData() const
{
    storage::MaintenanceContext context;
    const storage::RecoveryStore drafts;
    for (auto it = m_workspaces.cbegin(); it != m_workspaces.cend(); ++it) {
        context.liveIdentities.insert(it.value()->identity());
        context.liveDrafts.insert(drafts.draftPath(it.key()->filePath(), it.key()->documentId()));
        if (!it.key()->filePath().isEmpty())
            context.livePaths.insert(it.key()->filePath());
        context.liveStagingDirectories.unite(it.key()->stagingFolders());
    }
    return context;
}

bool MainWindow::clearAssistantHistory(bool includingCheckpoints)
{
    ai::Workspace *first = m_workspaces.value(currentTab());
    if (!first)
        return false;
    const bool cleared = first->clearAllHistory(includingCheckpoints);
    // Even a partial failure removed what the others still show.
    for (ai::Workspace *workspace : std::as_const(m_workspaces)) {
        if (workspace != first)
            workspace->forgetClearedHistory(includingCheckpoints);
    }
    return cleared;
}

void MainWindow::applyAssistantAvailability()
{
    const bool enabled = m_aiSettings.isEnabled();
    m_rail->setPaneAvailable(kAssistantPane, enabled);
    if (QAction *action = m_paneActions[kAssistantPane]) {
        action->setVisible(enabled);
        action->setEnabled(enabled);
    }
    for (auto it = m_workspaces.cbegin(); it != m_workspaces.cend(); ++it)
        it.key()->setAssistantAvailable(enabled);
    if (enabled || m_panes->isHidden() || m_panes->currentIndex() != kAssistantPane)
        return;
    // Behind the preferences, which stay open.
    m_panes->hide();
    m_rail->setActivePane(-1);
    if (QAction *action = m_paneActions[kAssistantPane])
        action->setChecked(false);
    QSettings().setValue(QStringLiteral("window/activePane"), -1);
}

void MainWindow::assistantWorkChanged()
{
    QSet<QString> profiles;
    for (const ai::Workspace *workspace : std::as_const(m_workspaces)) {
        if (workspace->isWorking())
            profiles.insert(workspace->effectiveConfiguration().id);
    }
    m_preferencesView->setWorking(profiles);
}

bool MainWindow::closeTab(int index)
{
    auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(index));
    auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
    if (!tab)
        return true;
    if (tab->isDirty() && !tab->isBlank()) {
        const auto choice = QMessageBox::question(
            this, tr("Save changes?"),
            tr("“%1” has unsaved changes.").arg(tab->title()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (choice == QMessageBox::Cancel || (choice == QMessageBox::Save && !saveTab(tab)))
            return false;
    }
    removeTab(index);
    return true;
}

void MainWindow::removeTab(int index)
{
    auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(index));
    auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
    if (!tab)
        return;
    if (ai::Workspace *workspace = m_workspaces.take(tab)) {
        if (tab == currentTab())
            m_assistantPane->setWorkspace(nullptr);
        workspace->stop();
        workspace->discardUntitledSession();
        delete workspace;
        assistantWorkChanged();
    }
    tab->removeRecoveryDraft();
    tab->discardUnusedImageCopies();
    // Staged images go with the last document that shows them.
    QSet<QString> staged = tab->stagingFolders();
    for (const DocumentTab *other : tabs())
        if (other != tab && !staged.isEmpty())
            staged.subtract(other->stagingFolders());
    for (const QString &folder : std::as_const(staged))
        QDir(folder).removeRecursively();
    m_editorStack->removeWidget(surface);
    m_tabBar->removeTab(index);
    surface->deleteLater();
    if (m_editorStack->count() == 0)
        newDocument();
    else if (m_tabBar->currentIndex() >= 0)
        m_editorStack->setCurrentIndex(m_tabBar->currentIndex());
    updateChrome();
}

void MainWindow::refreshTitles()
{
    for (int i = 0; i < m_editorStack->count(); ++i) {
        auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(i));
        auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
        if (tab)
            m_tabBar->setTabText(i, tab->title());
    }
    updateChrome();
}

void MainWindow::updateChrome()
{
    DocumentTab *tab = currentTab();
    if (!tab)
        return;

    m_assistantPane->setWorkspace(m_workspaces.value(tab));

    // Header identity
    const QString path = tab->filePath();
    QString folder, title, ext;
    if (!path.isEmpty()) {
        const QFileInfo info(path);
        folder = paths::folderName(path);
        title = info.completeBaseName();
        ext = info.suffix();
    } else {
        title = tr("Untitled");
    }
    m_header->setDocumentIdentity(folder, title, ext, tab->isDirty());
    m_header->setSaveEnabled(tab->isDirty());
    m_header->setRenamable(path.isEmpty() || !tab->isLocked());

    // Ribbon + status bar follow the active editor
    m_ribbon->setEditor(tab);
    m_ribbon->setFormattingEnabled(!tab->isSourceMode() && !tab->isLocked());
    m_lockBanner->setVisible(tab->isLocked());
    updateImageNotices();
    m_statusBar->setEditor(tab);
    m_statusBar->setSourceMode(tab->isSourceMode());
    m_statusBar->setZoom(tab->zoom(), tab->fitsWidth());

    // Panes follow the active editor too
    m_contentsPane->setDocument(tab);
    m_searchPane->setDocument(tab);
    m_documentPane->setDocument(tab);
    m_workspacePane->setCurrentDocumentPath(path);
    updateDocumentsPane();
    rememberDocument();

    // Window title
    setWindowTitle(tab->title() + QStringLiteral(" — Downword"));
}

void MainWindow::updateImageNotices()
{
    const DocumentTab *tab = currentTab();
    const int blocked = tab->images().blockedCount();
    if (tab->offersRemoteImages())
        m_imageBanner->setText(blocked == 1
            ? tr("This document references 1 external image, which is blocked by default.")
            : tr("This document references %1 external images, which are blocked by default.").arg(blocked));
    m_imageBanner->setVisible(tab->offersRemoteImages());
    m_statusBar->setImages(tab->images().loadingCount(), tab->images().failedCount());
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() != QEvent::ActivationChange || !isActiveWindow())
        return;
    // Another app may have changed an image.
    for (DocumentTab *tab : tabs())
        tab->images().recheck();
    m_workspacePane->checkFolder();
}

void MainWindow::updateDocumentsPane()
{
    QSet<QString> edited;
    QList<OpenDocumentInfo> documents;
    QStringList openPaths;
    for (int i = 0; i < m_editorStack->count(); ++i) {
        auto *surface = qobject_cast<EditorSurface *>(m_editorStack->widget(i));
        auto *tab = surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
        if (!tab)
            continue;
        const QString path = tab->filePath();
        OpenDocumentInfo info;
        // The clean name without the tab title's dirty marker; the pane
        // shows the edited state as its own accent dot (macOS rows).
        info.title = path.isEmpty() ? tr("Untitled") : QFileInfo(path).fileName();
        info.folder = path.isEmpty() ? QString() : paths::folderName(path);
        info.active = i == m_tabBar->currentIndex();
        info.edited = tab->isDirty();
        info.tabIndex = i;
        documents.append(info);
        if (!path.isEmpty())
            openPaths.append(path);
        if (!path.isEmpty() && tab->isDirty())
            edited << path;
    }
    m_documentsPane->setOpenDocuments(documents);
    m_workspacePane->setEditedDocuments(edited);

    QStringList recents;
    for (const QString &path : m_recents.documents()) {
        if (!openPaths.contains(path))
            recents.append(path);
    }
    m_documentsPane->setRecents(recents);
}

void MainWindow::showPane(int index)
{
    if (m_mainStack->currentWidget() == m_preferencesView) {
        hidePreferences([this, index] { showPane(index); });
        return;
    }
    const bool show = index >= 0 && index < m_panes->count()
        && (index != kAssistantPane || m_aiSettings.isEnabled());
    const bool wasShown = m_panes->isVisible() && m_panes->currentIndex() == index;
    if (show && timingLog().isInfoEnabled()) {
        QElapsedTimer timer;
        timer.start();
        // Twice round the event loop, so that layout and painting are included.
        QTimer::singleShot(0, this, [this, index, timer] {
            QTimer::singleShot(0, this, [index, timer] {
                qCInfo(timingLog) << "pane" << index << "shown after" << timer.elapsed() << "ms";
            });
        });
    }
    m_panes->setVisible(show);
    if (show) {
        m_panes->setCurrentIndex(index);
        if (!wasShown && index == 3)
            m_searchPane->focusField();
        if (!wasShown && index == 4)
            m_assistantPane->focusInput();
    }
    // The rail follows the pane state (setActivePane does not re-emit).
    m_rail->setActivePane(show ? index : -1);
    for (int i = 0; i < int(std::size(m_paneActions)); ++i) {
        if (m_paneActions[i])
            m_paneActions[i]->setChecked(show && index == i);
    }
    if (!m_focusMode) // which only hides the pane for a while
        QSettings().setValue(QStringLiteral("window/activePane"), show ? index : -1);
}

void MainWindow::togglePane(int index)
{
    if (m_panes->isVisible() && m_panes->currentIndex() == index)
        showPane(-1);
    else
        showPane(index);
}

void MainWindow::closeActivePane()
{
    showPane(-1);
}

void MainWindow::applyFormatCommand(const QString &command)
{
    DocumentTab *tab = currentTab();
    // Formatting commands are refused in source mode (macOS guards its
    // formatting entry points with !isSourceMode).
    if (!tab || tab->isSourceMode())
        return;

    if (command == QLatin1String("image"))
        tab->insertImageFromFile();
    else if (command == QLatin1String("image-url"))
        tab->insertImageFromUrl();
    else if (command == QLatin1String("line-break"))
        tab->insertLineBreak();
    else
        Editing::applyCommand(tab, command, &tab->cellRect());
    tab->setFocus();
    m_ribbon->refreshState();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_preferencesView->session()->hasPendingChanges()) {
        event->ignore();
        hidePreferences([this] { close(); });
        return;
    }
    // Closing the tabs on the way out doesn't count as closing the document.
    const bool remembers = std::exchange(m_remembersDocument, false);
    for (int i = m_editorStack->count() - 1; i >= 0; --i) {
        m_tabBar->setCurrentIndex(i);
        if (!closeTab(i)) {
            m_remembersDocument = remembers;
            rememberDocument();
            event->ignore();
            return;
        }
    }
    QSettings settings;
    settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("window/splitter"), m_splitter->saveState());
    event->accept();
}
