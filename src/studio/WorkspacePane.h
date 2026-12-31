#pragma once

#include "WorkspaceIndex.h"
#include "studio/StudioPaneComponents.h"

#include <QElapsedTimer>
#include <QSet>
#include <QString>
#include <QStringList>

class IdentityHeader;
class QFileSystemModel;
class QLabel;
class QStackedWidget;
class QVBoxLayout;
class SearchField;
class WorkspaceTree;
namespace Studio {
class CheckBox;
}

// The Workspace pane: the open folder as a quiet tree of Markdown documents,
// with the folder identity and its actions above it. Without a folder it
// offers to open one and lists saved workspaces. What it is asked to do with
// files is up to the window, which knows the open documents.
class WorkspacePane : public StudioPane
{
    Q_OBJECT
public:
    explicit WorkspacePane(QWidget *parent = nullptr);

    WorkspaceIndex *index() { return &m_index; }
    WorkspaceTree *tree() const { return m_tree; }
    // Highlights the open document in the tree and in filter results.
    void setCurrentDocumentPath(const QString &path);
    void setEditedDocuments(const QSet<QString> &paths);
    void applyHiddenFiles(); // after the AI folder setting changed
    void checkFolder();      // whether it is still there
    void reveal(const QString &path);
    void beginRename(const QString &path);
    void focusFilter();
    void refreshTheme() override;

signals:
    void filePreviewRequested(const QString &path);
    void fileActivated(const QString &path);
    void renameRequested(const QString &path, const QString &name);
    void moveRequested(const QStringList &paths, const QString &folder);
    void importRequested(const QStringList &paths, const QString &folder);
    void newDocumentRequested(const QString &folder);
    void newFolderRequested(const QString &folder);
    void duplicateRequested(const QString &path);
    void trashRequested(const QString &path);
    void copyLinkRequested(const QString &path);

protected:
    void showEvent(QShowEvent *event) override;

private:
    // By value: the path may be one of the members these change.
    void openFolder(QString path);
    void setRoot(QString path);
    void chooseFolder();
    void showFolderMenu();
    void showItemMenu(const QString &path, const QPoint &at);
    void refreshTree();
    void updateFolderIdentity();
    void rebuildNoFolderPage();
    void rebuildIssuePage();
    void rebuildFilterResults();
    void updateBody();
    void updateEmptyNote();
    void saveExpanded();
    void restoreExpanded();
    void addSavedWorkspace(const QString &path);
    void removeSavedWorkspace(const QString &path);
    QStringList savedWorkspaces() const;

    WorkspaceIndex m_index;
    QString m_root;
    QString m_failed; // a folder that couldn't be opened, or is gone
    bool m_atLaunch = true;
    QString m_currentDocPath;
    QStringList m_results;

    IdentityHeader *m_identity;
    QWidget *m_folderBar;
    SearchField *m_filter;
    Hairline *m_folderRule;

    QStackedWidget *m_body;
    QWidget *m_noFolderPage;
    QWidget *m_noFolderHolder;
    QVBoxLayout *m_noFolderStack;
    QWidget *m_issuePage;
    QVBoxLayout *m_issueStack;
    QWidget *m_issueHolder;
    QWidget *m_treePage;
    EmptyNote *m_emptyNote;
    WorkspaceTree *m_tree;
    QFileSystemModel *m_model;
    QWidget *m_filterPage;
    QVBoxLayout *m_filterLayout;
    QWidget *m_footer;
    Studio::CheckBox *m_restore;
};
