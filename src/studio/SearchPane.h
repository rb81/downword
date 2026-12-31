#pragma once

#include "WorkspaceIndex.h"
#include "markdown/Navigation.h"

#include "studio/StudioPaneComponents.h"

#include <QList>
#include <QTimer>

#include <functional>

class DocumentTab;
class QLabel;
class QScrollArea;
class QToolButton;
class QVBoxLayout;
class SearchField;
class SecondaryButton;
namespace Studio {
class SegmentedControl;
}

// The Search pane: find in the current document with case / whole-word
// options, a match list with highlighted excerpts, previous/next navigation,
// and replace / replace all. With a workspace open, it also searches the text
// of every document in it.
class SearchPane : public StudioPane
{
    Q_OBJECT
public:
    explicit SearchPane(QWidget *parent = nullptr);

    // Follows the active editor; nullptr clears the results.
    void setDocument(DocumentTab *tab);
    // `openText` gives the text of documents with unsaved changes, by path.
    void setWorkspace(WorkspaceIndex *index, std::function<QHash<QString, QString>()> openText);
    void findInDocument(bool replace);
    void focusField();
    QString query() const;
    md::SearchOptions options() const;
    void refreshTheme() override;

signals:
    void navigateRequested(int pos, int length);
    // Match `index` of a file found in the workspace.
    void resultActivated(const workspace::FileMatches &file, int index);

protected:
    void showEvent(QShowEvent *event) override;

private:
    // One line in the results: a match, or the name of the file they're in.
    struct Entry
    {
        int file = -1;
        int match = -1;
    };

    bool searchesWorkspace() const;
    void setScope(bool workspace);
    void updateScope();
    void scheduleRefresh();
    void refresh();
    void searchWorkspace();
    void showFound(const workspace::Matches &found);
    void rebuildRows();
    void showMessage(const QString &text);
    void addRows(int count);
    PaneRow *matchRow(int number, const QString &excerpt, bool current);
    QWidget *fileHeader(const workspace::FileMatches &file);
    QWidget *workspaceNotes();
    bool isCurrentResult(int file, int match) const;
    void activateResult(int file, int match);
    void navigateToMatch(int index);
    void stepMatch(int delta);
    void replaceCurrent();
    void replaceAll();
    void updateReplaceVisibility();
    QString highlightedExcerpt(const QString &excerpt) const;

    DocumentTab *m_tab = nullptr;
    WorkspaceIndex *m_index = nullptr;
    std::function<QHash<QString, QString>()> m_openText;
    bool m_inWorkspace = false;
    bool m_isStale = false; // changed while hidden
    workspace::Matches m_found;
    bool m_hasFound = false;
    QString m_openedFile;
    int m_openedMatch = -1;
    QTimer m_refreshTimer;

    Studio::SegmentedControl *m_scope;
    SearchField *m_field;
    QToolButton *m_prevButton;
    QToolButton *m_nextButton;
    QToolButton *m_caseButton;
    QToolButton *m_wholeButton;
    QToolButton *m_replaceToggle;
    SearchField *m_replaceField;
    SecondaryButton *m_replaceButton;
    SecondaryButton *m_replaceAllButton;
    QWidget *m_replaceRow;
    QWidget *m_resultsHolder;
    QVBoxLayout *m_stack;

    QList<md::SearchMatch> m_matches;
    int m_currentMatch = -1;
    QList<PaneRow *> m_rows;
    QList<Entry> m_entries;
    int m_shownEntries = 0;
    int m_numberWidth = 0;
    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_list = nullptr;
};
