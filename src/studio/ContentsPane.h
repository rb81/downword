#pragma once

#include "markdown/Navigation.h"

#include "studio/StudioPaneComponents.h"

#include <QList>
#include <QTimer>

class DocumentTab;
class QLabel;
class QVBoxLayout;
class PaneRow;

// The Contents pane: the document title card and the heading outline.
// Rows are numbered at the top level (a lone top-level heading reads as the
// document's own title), indented by depth, and the section under the caret
// stays highlighted. Clicking a row moves the caret to that heading; the
// current row can move its section up or down.
class ContentsPane : public StudioPane
{
    Q_OBJECT
public:
    explicit ContentsPane(QWidget *parent = nullptr);

    // Follows the active editor; nullptr clears the pane.
    void setDocument(DocumentTab *tab);
    void refreshTheme() override;

signals:
    void navigateRequested(int pos);

private:
    void scheduleRebuild();
    void rebuild();
    void scheduleCurrentUpdate();
    void updateCurrentSection();
    void styleRow(PaneRow *row, const md::OutlineItem &item, bool current);
    QWidget *moveControls(const md::OutlineItem &item);

    DocumentTab *m_tab = nullptr;
    QTimer m_rebuildTimer;
    QTimer m_currentTimer;

    QLabel *m_cardTitle;
    QLabel *m_cardCount;
    QWidget *m_rowsHolder;
    QVBoxLayout *m_stack;

    QList<md::OutlineItem> m_items;
    QList<PaneRow *> m_rows;
    int m_currentId = -1;
    int m_topLevel = 1; // the level of the numbered rows
};
