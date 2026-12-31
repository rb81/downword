#include "WorkspacePane.h"

#include "AppPreferences.h"
#include "FileManager.h"

#include "studio/IdentityHeader.h"
#include "studio/PreferencesControls.h"
#include "studio/StudioIcons.h"
#include "studio/StudioTheme.h"
#include "studio/WorkspaceTree.h"
#include "DisplayPath.h"

#include <QAction>
#include <QDir>
#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QUrl>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QVBoxLayout>

using namespace Studio;

namespace {

constexpr int savedWorkspacesLimit = 10;

// Replaces the region widget at `index` in `layout` with a fresh one and
// returns it; the old widget is deleted later. Panes rebuild their row
// regions this way while persistent chrome (filter fields, rules) stays put.
QWidget *replaceRegion(QVBoxLayout *layout, int index, QWidget *old)
{
    layout->removeWidget(old);
    old->deleteLater();
    auto *fresh = new QWidget;
    layout->insertWidget(index, fresh);
    return fresh;
}

class Footer : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter(this).fillRect(0, 0, width(), 1, currentPalette().line);
    }
};

const QString kRoot = QStringLiteral("workspace/root");
const QString kSaved = QStringLiteral("workspace/saved");
const QString kExpanded = QStringLiteral("workspace/expanded");

QString folderName(const QString &path)
{
    const QString name = QDir(path).dirName();
    return name.isEmpty() ? path : name;
}

// Two folders of the same name are told apart by where they are.
QString listedName(const QString &path, const QStringList &all)
{
    const QString name = folderName(path);
    for (const QString &other : all)
        if (other != path && folderName(other) == name)
            return QStringLiteral("%1 — %2").arg(name, paths::folderName(path));
    return name;
}

} // namespace

WorkspacePane::WorkspacePane(QWidget *parent)
    : StudioPane(tr("Workspace"), parent)
{

    // ---- Folder bar (identity header + filter), hidden without a folder ----
    m_folderBar = new QWidget(this);
    auto *barLayout = new QVBoxLayout(m_folderBar);
    // The folder row brings its own padding above and below.
    barLayout->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter,
                                  Metrics::paneGutter);
    barLayout->setSpacing(Spacing::control);

    m_identity = new IdentityHeader(QStringLiteral("folder"), m_folderBar);
    barLayout->addWidget(m_identity);
    connect(m_identity, &QAbstractButton::clicked, this,
            &WorkspacePane::showFolderMenu);

    m_filter = new SearchField(tr("Find in workspace…"), m_folderBar);
    barLayout->addWidget(m_filter);

    contentLayout()->addWidget(m_folderBar);
    m_folderRule = new Hairline(this);
    contentLayout()->addWidget(m_folderRule);

    // ---- Body: no-folder page, tree, filter results ----
    m_body = new QStackedWidget(this);
    contentLayout()->addWidget(m_body, 1);

    m_noFolderPage = new QWidget;
    m_noFolderStack = new QVBoxLayout(m_noFolderPage);
    m_noFolderStack->setContentsMargins(0, 0, 0, 0);
    m_noFolderStack->setSpacing(0);
    m_noFolderHolder = new QWidget;
    m_noFolderStack->addWidget(m_noFolderHolder);
    m_body->addWidget(m_noFolderPage);

    m_issuePage = new QWidget;
    m_issueStack = new QVBoxLayout(m_issuePage);
    m_issueStack->setContentsMargins(0, 0, 0, 0);
    m_issueHolder = new QWidget;
    m_issueStack->addWidget(m_issueHolder);
    m_body->addWidget(m_issuePage);

    m_model = new QFileSystemModel(this);
    // Hidden entries are read for the AI folders; the tree hides the rest.
    m_model->setFilter(QDir::AllDirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    m_model->setNameFilters({QStringLiteral("*.md"), QStringLiteral("*.markdown"),
                             QStringLiteral("*.txt")});
    m_model->setNameFilterDisables(false);

    m_tree = new WorkspaceTree(m_model);
    m_treePage = new QWidget;
    auto *treeLayout = new QVBoxLayout(m_treePage);
    treeLayout->setContentsMargins(0, Spacing::group, 0, 0);
    treeLayout->setSpacing(0);
    m_emptyNote = new EmptyNote(tr("This folder has no Markdown documents or subfolders."), true);
    m_emptyNote->hide();
    treeLayout->addWidget(m_emptyNote);
    treeLayout->addWidget(m_tree, 1);
    m_body->addWidget(m_treePage);
    // Single-click previews a file (VS Code style) or toggles a folder;
    // double-click or keyboard activation pins/opens it permanently.
    connect(m_tree, &QTreeView::clicked, this, [this](const QModelIndex &index) {
        if (!index.isValid())
            return;
        if (m_model->isDir(index))
            m_tree->setExpanded(index, !m_tree->isExpanded(index));
        else
            emit filePreviewRequested(m_model->filePath(index));
    });
    connect(m_tree, &WorkspaceTree::openRequested, this, &WorkspacePane::fileActivated);
    connect(m_tree, &WorkspaceTree::previewRequested, this, &WorkspacePane::filePreviewRequested);
    connect(m_tree, &WorkspaceTree::renameRequested, this, &WorkspacePane::renameRequested);
    connect(m_tree, &WorkspaceTree::moveRequested, this, &WorkspacePane::moveRequested);
    connect(m_tree, &WorkspaceTree::importRequested, this, &WorkspacePane::importRequested);
    connect(m_tree, &WorkspaceTree::trashRequested, this, &WorkspacePane::trashRequested);
    connect(m_tree, &WorkspaceTree::menuRequested, this, &WorkspacePane::showItemMenu);
    connect(m_tree, &WorkspaceTree::contentChanged, this, &WorkspacePane::updateEmptyNote);
    connect(m_tree, &QTreeView::expanded, this, &WorkspacePane::saveExpanded);
    connect(m_tree, &QTreeView::collapsed, this, &WorkspacePane::saveExpanded);

    m_filterPage = new QWidget;
    m_filterLayout = new QVBoxLayout(m_filterPage);
    m_filterLayout->setContentsMargins(0, 0, 0, 0);
    m_filterLayout->setSpacing(0);
    m_body->addWidget(m_filterPage);

    m_footer = new Footer;
    m_footer->setMinimumHeight(Metrics::statusHeight);
    auto *bottom = new QHBoxLayout(m_footer);
    bottom->setContentsMargins(Metrics::paneGutter + Spacing::control, Spacing::detail, Metrics::paneGutter, Spacing::detail);
    m_restore = new CheckBox(tr("Reopen when Downword starts"));
    m_restore->setToolTip(tr("Resume last workspace and document"));
    connect(m_restore, &QAbstractButton::toggled, this, [](bool on) { AppPreferences::resumeSession.set(on); });
    bottom->addWidget(m_restore);
    bottom->addStretch(1);
    contentLayout()->addWidget(m_footer);

    connect(m_filter, &SearchField::textChanged, this, [this] {
        if (!m_filter->text().trimmed().isEmpty())
            m_index.refreshIfStale();
        updateBody();
    });
    connect(m_filter, &SearchField::returnPressed, this, [this] {
        if (!m_filter->text().trimmed().isEmpty() && !m_results.isEmpty())
            emit fileActivated(m_results.first());
    });
    connect(&m_index, &WorkspaceIndex::changed, this, [this] {
        if (!m_root.isEmpty() && !m_filter->text().trimmed().isEmpty())
            rebuildFilterResults();
    });

    openFolder(AppPreferences::resumeSession.isOn() ? QSettings().value(kRoot).toString() : QString());
    m_atLaunch = false;
}

void WorkspacePane::showEvent(QShowEvent *event)
{
    StudioPane::showEvent(event);
    const QSignalBlocker blocker(m_restore);
    m_restore->setChecked(AppPreferences::resumeSession.isOn()); // Settings has it too
}

void WorkspacePane::setCurrentDocumentPath(const QString &path)
{
    if (m_currentDocPath == path)
        return;
    m_currentDocPath = path;
    m_tree->setOpenDocument(path);
    if (!m_filter->text().trimmed().isEmpty())
        rebuildFilterResults();
}

void WorkspacePane::setEditedDocuments(const QSet<QString> &paths) { m_tree->setEditedDocuments(paths); }

QStringList WorkspacePane::savedWorkspaces() const
{
    return QSettings().value(kSaved).toStringList();
}

void WorkspacePane::addSavedWorkspace(const QString &path)
{
    QStringList saved = savedWorkspaces();
    saved.removeAll(path);
    saved.prepend(path);
    while (saved.size() > savedWorkspacesLimit)
        saved.removeLast();
    QSettings().setValue(kSaved, saved);
}

void WorkspacePane::removeSavedWorkspace(const QString &path)
{
    QStringList saved = savedWorkspaces();
    if (saved.removeAll(path) > 0)
        QSettings().setValue(kSaved, saved);
}

void WorkspacePane::updateFolderIdentity()
{
    m_identity->setIdentity(folderName(m_root), {}, paths::location(m_root), m_root);
}

// Nothing changes when the folder can't be read, apart from the page that
// says so. The last workspace is only forgotten when the user says to.
void WorkspacePane::openFolder(QString path)
{
    const QFileInfo info(path);
    if (!path.isEmpty() && (!info.isDir() || !info.isReadable())) {
        m_failed = path;
        rebuildIssuePage();
        if (m_atLaunch)
            rebuildNoFolderPage();
        updateBody();
        return;
    }
    setRoot(path);
}

void WorkspacePane::setRoot(QString path)
{
    m_failed.clear();
    m_root = path;
    if (!m_atLaunch)
        QSettings().setValue(kRoot, path);
    if (!path.isEmpty()) {
        addSavedWorkspace(path);
        updateFolderIdentity();
        m_filter->clear();
        m_model->setRootPath(path);
        m_tree->setRootIndex(m_model->index(path));
        m_tree->applyHiddenFiles();
        restoreExpanded();
    }
    m_index.setRoot(path);
    rebuildNoFolderPage(); // the saved list may have changed
    updateBody();
}

void WorkspacePane::saveExpanded()
{
    if (m_root.isEmpty())
        return;
    QStringList open;
    QList<QModelIndex> folders{m_tree->rootIndex()};
    while (!folders.isEmpty()) {
        const QModelIndex folder = folders.takeLast();
        for (int row = 0; row < m_model->rowCount(folder); ++row) {
            const QModelIndex index = m_model->index(row, 0, folder);
            if (m_model->isDir(index) && m_tree->isExpanded(index)) {
                open << QDir(m_root).relativeFilePath(m_model->filePath(index));
                folders << index;
            }
        }
    }
    QVariantMap all = QSettings().value(kExpanded).toMap();
    const QStringList saved = savedWorkspaces();
    for (const QString &root : all.keys())
        if (!saved.contains(root))
            all.remove(root);
    all.insert(m_root, open);
    QSettings().setValue(kExpanded, all);
}

void WorkspacePane::restoreExpanded()
{
    const QStringList open = QSettings().value(kExpanded).toMap().value(m_root).toStringList();
    const QSignalBlocker blocker(m_tree); // the list would be saved half done
    for (const QString &folder : open) {
        const QString path = m_root + QLatin1Char('/') + folder;
        if (QFileInfo(path).isDir())
            m_tree->setExpanded(m_model->index(path), true);
    }
}

void WorkspacePane::checkFolder()
{
    if (!m_failed.isEmpty()) {
        if (QFileInfo(m_failed).isDir() && QFileInfo(m_failed).isReadable())
            openFolder(m_failed); // it is back
        return;
    }
    if (m_root.isEmpty())
        return;
    const QFileInfo info(m_root);
    if (info.isDir() && info.isReadable())
        return;
    m_failed = m_root;
    rebuildIssuePage();
    updateBody();
}

void WorkspacePane::reveal(const QString &path)
{
    m_filter->clear();
    m_tree->reveal(path);
}

void WorkspacePane::beginRename(const QString &path)
{
    m_filter->clear();
    m_tree->beginRename(path);
}

void WorkspacePane::focusFilter() { m_filter->focusField(); }

void WorkspacePane::chooseFolder()
{
    // QFileDialog routes through the desktop portal under Flatpak, so this
    // stays sandbox-safe.
    QFileDialog dialog(this, tr("Open Workspace"), m_root);
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly);
    Studio::showHiddenFilesIfWanted(dialog);
    if (dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty())
        openFolder(QDir::cleanPath(dialog.selectedFiles().first()));
}

void WorkspacePane::applyHiddenFiles()
{
    m_tree->applyHiddenFiles();
    m_index.refresh();
    updateBody();
}

void WorkspacePane::refreshTree()
{
    checkFolder();
    if (m_root.isEmpty() || !m_failed.isEmpty())
        return;
    // Watching misses changes on some network drives; a new root is read anew.
    const QString open = m_model->filePath(m_tree->currentIndex());
    m_model->setRootPath(QString());
    m_model->setRootPath(m_root);
    m_tree->setRootIndex(m_model->index(m_root));
    m_tree->applyHiddenFiles();
    m_tree->reveal(open);
    m_index.refresh();
}

void WorkspacePane::showFolderMenu()
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto icon = [](const char *name) { return Studio::secondaryIcon(QLatin1String(name), Metrics::compactIcon); };
    const QStringList saved = savedWorkspaces();
    for (const QString &path : saved) {
        QAction *action = menu->addAction(listedName(path, saved).replace(QLatin1Char('&'), QLatin1String("&&")));
        action->setCheckable(true);
        action->setChecked(path == m_root);
        connect(action, &QAction::triggered, this, [this, path] { openFolder(path); });
    }
    if (!saved.isEmpty()) {
        menu->addAction(tr("Clear Workspaces"), this, [this] {
            QSettings().remove(kSaved);
            rebuildNoFolderPage();
        });
        menu->addSeparator();
    }
    menu->addAction(icon("file-plus"), tr("New Document"), this, [this] { emit newDocumentRequested(m_root); });
    menu->addAction(icon("folder-plus"), tr("New Folder"), this, [this] { emit newFolderRequested(m_root); });
    menu->addSeparator();
    menu->addAction(icon("folder"), tr("Open Workspace…"), this, &WorkspacePane::chooseFolder);
    menu->addAction(icon("arrow-up-right"), tr("Show in File Manager"), this, [this] { showInFileManager(m_root); });
    menu->addAction(icon("refresh"), tr("Refresh"), this, &WorkspacePane::refreshTree);
    menu->addAction(icon("close"), tr("Close Workspace"), this, [this] { openFolder(QString()); });
    menu->popup(m_identity->mapToGlobal(QPoint(0, m_identity->height() + Spacing::detail)));
}

void WorkspacePane::showItemMenu(const QString &path, const QPoint &at)
{
    QMenu menu(this);
    const auto icon = [](const char *name) { return Studio::secondaryIcon(QLatin1String(name), Metrics::compactIcon); };
    const QFileInfo info(path.isEmpty() ? m_root : path);
    const QString folder = info.isDir() ? info.filePath() : info.absolutePath();
    menu.addAction(icon("file-plus"), tr("New Document"), this, [this, folder] { emit newDocumentRequested(folder); });
    menu.addAction(icon("folder-plus"), tr("New Folder"), this, [this, folder] { emit newFolderRequested(folder); });
    menu.addSeparator();
    if (!path.isEmpty()) {
        menu.addAction(icon("edit"), tr("Rename"), this, [this, path] { beginRename(path); });
        if (!info.isDir())
            menu.addAction(icon("copy"), tr("Duplicate"), this, [this, path] { emit duplicateRequested(path); });
        menu.addAction(icon("trash"), tr("Move to Trash"), this, [this, path] { emit trashRequested(path); });
        menu.addSeparator();
    }
    menu.addAction(icon("arrow-up-right"), tr("Show in File Manager"), this, [this, info] { showInFileManager(info.filePath()); });
    if (!path.isEmpty()) {
        menu.addAction(icon("link"), tr("Copy File URL"), this, [path] {
            auto *data = new QMimeData;
            const QUrl url = QUrl::fromLocalFile(path);
            data->setUrls({url});
            data->setText(url.toString(QUrl::FullyEncoded));
            QGuiApplication::clipboard()->setMimeData(data);
        });
        QAction *link = menu.addAction(icon("markdown"), tr("Copy Relative Link"), this, [this, path] { emit copyLinkRequested(path); });
        link->setEnabled(!m_currentDocPath.isEmpty());
        menu.setToolTipsVisible(true);
        link->setToolTip(link->isEnabled() ? tr("A Markdown link from the open document to this one")
                                           : tr("Save the open document first, so the link has a place to start from"));
    }
    menu.exec(at);
}

void WorkspacePane::rebuildIssuePage()
{
    m_issueHolder = replaceRegion(m_issueStack, 0, m_issueHolder);
    if (m_failed.isEmpty())
        return;
    const bool missing = !QFileInfo(m_failed).isDir();
    const QString name = folderName(m_failed);
    auto *layout = new QVBoxLayout(m_issueHolder);
    layout->setContentsMargins(Metrics::paneHeaderLeading, Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter);
    layout->setSpacing(Spacing::control);
    auto *mark = new IconView(missing ? QStringLiteral("folder-question") : QStringLiteral("lock"), &Palette::secondary, Metrics::actionIcon);
    layout->addWidget(mark, 0, Qt::AlignLeft);
    auto *title = Text::title(missing ? tr("Folder Not Found") : tr("Folder Can’t Be Read"));
    title->setObjectName(QStringLiteral("workspaceIssue"));
    layout->addWidget(title);
    auto *note = Text::note(!missing ? tr("Downword doesn’t have permission to read “%1”.").arg(name)
                            : m_atLaunch ? tr("“%1” was moved, renamed or deleted while Downword was closed.").arg(name)
                                         : tr("“%1” was moved or deleted.").arg(name));
    note->setToolTip(paths::location(m_failed));
    layout->addWidget(note);
    layout->addSpacing(Spacing::detail);

    const auto button = [layout](const QString &text, ActionButton::Kind kind, const QString &icon) {
        auto *made = new ActionButton(text, kind, icon);
        layout->addWidget(made, 0, Qt::AlignLeft);
        return made;
    };
    connect(button(tr("Try Again"), ActionButton::Secondary, QStringLiteral("refresh")), &QAbstractButton::clicked, this,
            [this] { openFolder(m_failed); });
    connect(button(tr("Open Workspace…"), ActionButton::Secondary, QStringLiteral("folder")), &QAbstractButton::clicked,
            this, &WorkspacePane::chooseFolder);
    // The workspace before this one is still open.
    const bool other = !m_root.isEmpty() && m_root != m_failed;
    connect(button(other ? tr("Back to “%1”").arg(folderName(m_root)) : tr("Close Workspace"), ActionButton::Secondary,
                   other ? QStringLiteral("chevron-left") : QStringLiteral("close")),
            &QAbstractButton::clicked, this, [this, missing, other] {
                if (missing)
                    removeSavedWorkspace(m_failed);
                m_failed.clear();
                if (!other) {
                    setRoot(QString());
                } else {
                    rebuildNoFolderPage();
                    updateBody();
                }
            });
    layout->addStretch(1);
}

void WorkspacePane::updateEmptyNote()
{
    m_emptyNote->setVisible(m_index.isReady() && m_index.listing().documents.isEmpty() && !m_tree->showsAnything());
}

void WorkspacePane::rebuildNoFolderPage()
{
    m_noFolderHolder = replaceRegion(m_noFolderStack, 0, m_noFolderHolder);
    auto *scroll = new QScrollArea(m_noFolderHolder);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
                              "QScrollArea { background: transparent; border: none; }"
                              "QScrollArea > QWidget > QWidget { background: transparent; }"));
    auto *outer = new QVBoxLayout(m_noFolderHolder);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter,
                               Metrics::paneGutter);
    layout->setSpacing(Spacing::group);

    layout->addWidget(new EmptyNote(
        tr("Open a folder to browse its Markdown documents and subfolders."), false, content));

    auto *openButton = new SecondaryButton(tr("Open Workspace…"), content);
    openButton->setLeadingIcon(QStringLiteral("folder-plus"));
    connect(openButton, &QPushButton::clicked, this, &WorkspacePane::chooseFolder);
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(Spacing::control, 0, 0, 0);
    buttonRow->addWidget(openButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);

    const QStringList saved = savedWorkspaces();
    if (!saved.isEmpty()) {
        layout->addSpacing(Spacing::block - Spacing::group);
        auto *savedLayout = new QVBoxLayout;
        savedLayout->setContentsMargins(0, 0, 0, 0);
        savedLayout->setSpacing(Spacing::row);
        savedLayout->addWidget(new SectionTitle(tr("Saved workspaces"), content));
        for (const QString &path : saved) {
            auto *row = new PaneRow(content);
            row->setLeadingIcon(QStringLiteral("folder"), currentPalette().accent);
            row->setTitle(listedName(path, saved));
            row->setAccessibleName(listedName(path, saved));
            row->setTrailingIcon(QStringLiteral("close"), tr("Remove from Saved"));
            row->setToolTip(paths::location(path));
            row->setMinimumHeight(Metrics::fieldHeight);
            connect(row, &PaneRow::clicked, this, [this, path] { openFolder(path); });
            connect(row, &PaneRow::trailingClicked, this, [this, path] {
                removeSavedWorkspace(path);
                rebuildNoFolderPage();
            });
            savedLayout->addWidget(row);
        }
        layout->addLayout(savedLayout);
    }
    layout->addStretch(1);
    scroll->setWidget(content);
}

void WorkspacePane::updateBody()
{
    const bool open = !m_root.isEmpty() && m_failed.isEmpty();
    m_folderBar->setVisible(open);
    m_folderRule->setVisible(open);
    if (!m_failed.isEmpty()) {
        m_body->setCurrentWidget(m_issuePage);
    } else if (!open) {
        m_body->setCurrentWidget(m_noFolderPage);
    } else if (!m_filter->text().trimmed().isEmpty()) {
        rebuildFilterResults();
        m_body->setCurrentWidget(m_filterPage);
    } else {
        updateEmptyNote();
        m_body->setCurrentWidget(m_treePage);
    }
}

void WorkspacePane::rebuildFilterResults()
{
    QLayoutItem *item;
    while ((item = m_filterLayout->takeAt(0)) != nullptr) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    m_results.clear();
    const Palette p = currentPalette();
    const auto matches = workspace::ranked(m_filter->text(), m_index.listing().documents);
    if (matches.isEmpty()) {
        m_filterLayout->addWidget(new EmptyNote(m_index.isReady() ? tr("No matching documents.") : tr("Finding documents…"),
                                                true, m_filterPage));
        m_filterLayout->addStretch(1);
        return;
    }

    auto *scroll = new QScrollArea(m_filterPage);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
                              "QScrollArea { background: transparent; border: none; }"
                              "QScrollArea > QWidget > QWidget { background: transparent; }"));
    m_filterLayout->addWidget(scroll, 1);

    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter,
                             Metrics::paneGutter);
    rows->setSpacing(Spacing::row);

    for (const workspace::Candidate &match : matches) {
        const QString path = match.path;
        const QString suffix = QFileInfo(path).suffix();
        m_results << path;
        auto *row = new PaneRow(content);
        row->setLeadingIcon(QStringLiteral("page"), path == m_currentDocPath ? p.accent : p.secondary);
        row->setTitleHtml(QStringLiteral("<span style=\"color:%1\">%2</span><span style=\"color:%3\">.%4</span>")
                              .arg(p.ink.name(), match.name().toHtmlEscaped(), p.tertiary.name(), suffix.toHtmlEscaped()));
        row->titleLabel()->setStyleSheet(QStringLiteral("font-size: %1pt; font-weight: 400;").arg(Typography::body));
        row->setAccessibleName(QFileInfo(path).fileName());
        row->setSubtitle(match.location);
        row->setToolTip(paths::location(path));
        row->setMinimumHeight(Metrics::fieldHeight);
        row->setSelected(path == m_currentDocPath);
        connect(row, &PaneRow::clicked, this, [this, path] { emit fileActivated(path); });
        rows->addWidget(row);
    }
    if (m_index.listing().isTruncated)
        rows->addWidget(new EmptyNote(tr("This folder is too large to search completely. Some documents may be missing."),
                                      false, content));
    rows->addStretch(1);
    scroll->setWidget(content);
}

void WorkspacePane::refreshTheme()
{
    StudioPane::refreshTheme();
    m_identity->refreshTheme();
    m_emptyNote->refreshTheme();
    rebuildNoFolderPage();
    rebuildIssuePage();
    if (!m_filter->text().trimmed().isEmpty())
        rebuildFilterResults();
    m_tree->viewport()->update();
}
