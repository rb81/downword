// What the Workspace pane, Quick Open and links ask of the window: opening
// files, and changes to files that may be open in a tab.

#include "MainWindow.h"

#include "DocumentTab.h"
#include "FileManager.h"
#include "FileOperations.h"
#include "MediaFiles.h"
#include "WorkspaceIndex.h"
#include "ai/Workspace.h"
#include "studio/PreferencesControls.h"
#include "studio/PreferencesView.h"
#include "studio/QuickOpen.h"
#include "studio/SearchPane.h"
#include "studio/WorkspacePane.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QUrl>

void MainWindow::connectWorkspacePane()
{
    connect(m_workspacePane, &WorkspacePane::filePreviewRequested, this, &MainWindow::previewPath);
    connect(m_workspacePane, &WorkspacePane::fileActivated, this, &MainWindow::openPath);
    connect(m_workspacePane, &WorkspacePane::renameRequested, this, &MainWindow::renameFile);
    connect(m_workspacePane, &WorkspacePane::moveRequested, this, [this](const QStringList &paths, const QString &folder) {
        for (const QString &path : paths) {
            QString error;
            if (!mayChange(path))
                return;
            const auto move = files::move(path, folder, &error);
            if (!move) {
                Studio::inform(this, tr("Couldn’t move “%1”").arg(QFileInfo(path).fileName()), error);
                return;
            }
            follow(*move);
            m_workspacePane->reveal(move->to);
        }
    });
    connect(m_workspacePane, &WorkspacePane::importRequested, this, [this](const QStringList &paths, const QString &folder) {
        QString error;
        const QStringList added = files::importDocuments(paths, folder, &error);
        if (!added.isEmpty()) {
            m_workspacePane->index()->refresh();
            m_workspacePane->reveal(added.last());
            openPath(added.first());
        }
        if (!error.isEmpty())
            Studio::inform(this, tr("Couldn’t add every document"), error);
    });
    connect(m_workspacePane, &WorkspacePane::newDocumentRequested, this, [this](const QString &folder) {
        QString error;
        const QString path = files::createDocument(folder, &error);
        if (path.isEmpty()) {
            Studio::inform(this, tr("Couldn’t create the document"), error);
            return;
        }
        m_workspacePane->index()->refresh();
        openPath(path);
        m_workspacePane->beginRename(path);
    });
    connect(m_workspacePane, &WorkspacePane::newFolderRequested, this, [this](const QString &folder) {
        QString error;
        const QString path = files::createFolder(folder, &error);
        if (path.isEmpty())
            Studio::inform(this, tr("Couldn’t create the folder"), error);
        else
            m_workspacePane->beginRename(path);
    });
    connect(m_workspacePane, &WorkspacePane::duplicateRequested, this, [this](const QString &path) {
        QString error;
        const QString copy = files::duplicate(path, &error);
        if (copy.isEmpty()) {
            Studio::inform(this, tr("Couldn’t duplicate “%1”").arg(QFileInfo(path).fileName()), error);
            return;
        }
        m_workspacePane->index()->refresh();
        m_workspacePane->reveal(copy);
    });
    connect(m_workspacePane, &WorkspacePane::trashRequested, this, &MainWindow::trashFile);
    connect(m_workspacePane, &WorkspacePane::copyLinkRequested, this, [this](const QString &path) {
        const DocumentTab *tab = currentTab();
        if (!tab || tab->filePath().isEmpty())
            return;
        const QString address = files::relativePath(QFileInfo(tab->filePath()).absolutePath(), path);
        const QString title = files::isDocument(path) ? workspace::documentTitle(path) : QFileInfo(path).fileName();
        QGuiApplication::clipboard()->setText(workspace::markdownLink(title, media::encodedAddress(address)));
    });
    connect(m_workspacePane->index(), &WorkspaceIndex::changed, this, &MainWindow::updateQuickOpenAction);
    m_searchPane->setWorkspace(m_workspacePane->index(), [this] {
        QHash<QString, QString> unsaved;
        for (const DocumentTab *tab : tabs())
            if (tab->isDirty() && !tab->filePath().isEmpty())
                unsaved.insert(tab->filePath(), tab->markdown());
        return unsaved;
    });
    connect(m_searchPane, &SearchPane::resultActivated, this, &MainWindow::openSearchResult);
}

void MainWindow::find(bool replace)
{
    if (m_mainStack->currentWidget() == m_preferencesView) {
        m_preferencesView->focusSearch();
        return;
    }
    showPane(3);
    m_searchPane->findInDocument(replace);
}

// The page may lay its text out differently from the file, so the match is
// looked for again: the same words, or else the one in the same place.
void MainWindow::openSearchResult(const workspace::FileMatches &file, int index)
{
    openPath(file.path);
    DocumentTab *tab = currentTab();
    if (!tab || tab != tabFor(file.path) || index >= file.matches.size())
        return;
    const auto matches = md::matches(tab->document(), m_searchPane->query(), m_searchPane->options());
    if (matches.isEmpty())
        return;
    const QString wanted = file.matches[index].excerpt;
    int repeat = 0;
    for (int i = 0; i < index; ++i)
        repeat += file.matches[i].excerpt == wanted;
    int chosen = qMin(index, int(matches.size()) - 1);
    for (int i = 0; i < matches.size(); ++i) {
        if (matches[i].excerpt == wanted && repeat-- == 0) {
            chosen = i;
            break;
        }
    }
    QTextCursor cursor(tab->document());
    cursor.setPosition(matches[chosen].pos);
    cursor.setPosition(matches[chosen].pos + matches[chosen].length, QTextCursor::KeepAnchor);
    tab->setTextCursor(cursor);
    tab->ensureCursorVisible();
    tab->setFocus();
}

void MainWindow::updateQuickOpenAction()
{
    if (m_quickOpenAction)
        m_quickOpenAction->setEnabled(!m_workspacePane->index()->root().isEmpty());
}

// The document itself, or every open one in the folder.
QList<DocumentTab *> MainWindow::openTabs(const QString &path) const
{
    QList<DocumentTab *> open;
    for (DocumentTab *tab : tabs())
        if (tab->filePath() == path || tab->filePath().startsWith(path + QLatin1Char('/')))
            open << tab;
    if (DocumentTab *same = tabFor(path); same && !open.contains(same))
        open << same;
    return open;
}

bool MainWindow::mayChange(const QString &path)
{
    for (const DocumentTab *tab : openTabs(path)) {
        if (!tab->isLocked())
            continue;
        Studio::inform(this, tr("The assistant is working in “%1”").arg(QFileInfo(tab->filePath()).fileName()),
                       tr("Try again when it’s done, or stop it first."));
        return false;
    }
    return true;
}

void MainWindow::renameFile(const QString &path, const QString &name)
{
    if (!mayChange(path))
        return;
    QString error;
    const auto move = files::rename(path, name, &error);
    if (!move) {
        Studio::inform(this, tr("Couldn’t rename “%1”").arg(QFileInfo(path).fileName()), error);
        return;
    }
    follow(*move);
}

void MainWindow::trashFile(const QString &path)
{
    if (!mayChange(path))
        return;
    const QString name = QFileInfo(path).fileName();
    const auto affected = openTabs(path);
    const auto edited = std::count_if(affected.begin(), affected.end(), [](const DocumentTab *tab) { return tab->isDirty(); });
    const auto move = [this, path, name] {
        QString error;
        if (!files::trash(path, &error)) {
            Studio::inform(this, tr("Couldn’t move “%1” to the Trash").arg(name), error);
            return;
        }
        for (const QString &recent : m_recents.documents())
            if (recent == path || recent.startsWith(path + QLatin1Char('/')))
                m_recents.remove(recent);
        for (DocumentTab *tab : openTabs(path))
            removeTab(int(tabs().indexOf(tab)));
        m_workspacePane->index()->refresh();
    };
    if (edited == 0) {
        move();
        return;
    }
    Studio::confirm(this, tr("Move “%1” to the Trash?").arg(name),
                    edited == 1 ? tr("The open document has unsaved changes. They will be lost.")
                                : tr("%1 open documents have unsaved changes. They will be lost.").arg(edited),
                    tr("Move to Trash"), move);
}

void MainWindow::showQuickOpen(const QString &query)
{
    if (m_workspacePane->index()->root().isEmpty())
        return;
    hidePreferences([this, query] {
        if (m_quickOpen) {
            m_quickOpen->dismiss();
            return;
        }
        m_quickOpen = new QuickOpen(m_workspacePane->index(), m_recents.documents(), m_mainStack);
        connect(m_quickOpen, &QuickOpen::chosen, this, &MainWindow::openPath);
        connect(m_quickOpen, &QuickOpen::dismissed, this, [this] {
            if (auto *tab = currentTab())
                tab->setFocus();
        });
        m_quickOpen->open(query);
    });
}

void MainWindow::followLink(DocumentTab *from, const QString &address)
{
    const auto target = workspace::linkTarget(address, from->filePath());
    if (!target) {
        const QUrl url(address);
        static const QStringList known{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("mailto"),
                                       QStringLiteral("tel")};
        if (known.contains(url.scheme().toLower())) {
            QDesktopServices::openUrl(url);
        } else if (url.scheme().isEmpty()) { // relative, in a document without a place
            Studio::inform(this, tr("This link starts from the document’s folder"),
                           tr("Save the document first, then open the link."));
        } else {
            Studio::confirm(this, tr("Open this link in another app?"),
                            address.left(300) + QStringLiteral("\n\n") + tr("Only open links you trust."), tr("Open"),
                            [url] { QDesktopServices::openUrl(url); });
        }
        return;
    }
    if (target->path == from->filePath()) {
        if (!target->anchor.isEmpty() && !from->goToAnchor(target->anchor))
            QApplication::beep();
        return;
    }
    const QFileInfo file(target->path);
    if (files::isDocument(target->path)) {
        if (!file.exists()) {
            offerMissingDocument(*target);
            return;
        }
        openPath(target->path);
        if (DocumentTab *tab = tabFor(target->path)) {
            tab->setFocus();
            if (!target->anchor.isEmpty() && !tab->goToAnchor(target->anchor))
                QApplication::beep();
        }
        return;
    }
    if (!file.exists()) {
        Studio::inform(this, tr("“%1” doesn’t exist").arg(file.fileName()),
                       tr("The linked file may have been renamed or moved."));
        return;
    }
    // It could be a program, so opening it is the user's call.
    auto *box = new QMessageBox(QMessageBox::Warning, tr("Open “%1”?").arg(file.fileName()),
                                tr("Open “%1”?").arg(file.fileName()), QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(tr("This link opens a file outside Downword. Only open files you trust."));
    QPushButton *open = box->addButton(tr("Open"), QMessageBox::AcceptRole);
    QPushButton *show = box->addButton(tr("Show in File Manager"), QMessageBox::ActionRole);
    box->setDefaultButton(box->addButton(QMessageBox::Cancel));
    connect(box, &QMessageBox::finished, this, [box, open, show, path = target->path] {
        if (box->clickedButton() == open)
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        else if (box->clickedButton() == show)
            showInFileManager(path);
    });
    box->open();
}

void MainWindow::offerMissingDocument(const workspace::LinkTarget &target)
{
    const QFileInfo file(target.path);
    const bool canLocate = !m_workspacePane->index()->root().isEmpty();
    const QString title = tr("“%1” doesn’t exist").arg(file.fileName());
    auto *box = new QMessageBox(QMessageBox::Question, title, title, QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(canLocate
        ? tr("The linked document may have been renamed or moved. You can look for it, or create a new document with this name.")
        : tr("The linked document may have been renamed or moved. You can create a new document with this name."));
    QPushButton *locate = canLocate ? box->addButton(tr("Locate…"), QMessageBox::ActionRole) : nullptr;
    QPushButton *create = box->addButton(tr("Create Document"), QMessageBox::AcceptRole);
    box->addButton(QMessageBox::Cancel);
    box->setDefaultButton(locate ? locate : create);
    connect(box, &QMessageBox::finished, this, [this, box, locate, create, path = target.path] {
        const QFileInfo file(path);
        if (locate && box->clickedButton() == locate) {
            showQuickOpen(file.completeBaseName());
        } else if (box->clickedButton() == create) {
            QFile made(path);
            if (!QDir().mkpath(file.absolutePath()) || !made.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                Studio::inform(this, tr("Couldn’t create the document"), made.errorString());
                return;
            }
            made.close();
            m_workspacePane->index()->refresh();
            openPath(path);
        }
    });
    box->open();
}
