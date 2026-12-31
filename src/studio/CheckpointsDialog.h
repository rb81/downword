#pragma once

#include "AssistantControls.h"

#include <QDialog>
#include <QPointer>
#include <QSet>
#include <QTextBrowser>

namespace ai {
class Workspace;
}

namespace Studio {

// A line diff with the unchanged stretches folded away.
class DiffView : public QTextBrowser
{
    Q_OBJECT
public:
    explicit DiffView(QWidget *parent = nullptr);
    void setVersions(const QString &before, const QString &after);
    // One version as it was, with nothing marked or folded.
    void setText(const QString &text);

    // A line of the diff, or a fold standing for `folded` lines.
    struct Row
    {
        int kind = 0; // ai::DiffLine::Kind, or -1 for a fold
        QString text;
        int folded = 0;
        int first = 0; // where the folded lines start
    };
    static QList<Row> rows(const QString &before, const QString &after, const QSet<int> &opened = {});

protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void render();
    QString m_before, m_after;
    QSet<int> m_opened;
    QColor m_applied;
    bool m_plain = false;
};

// The versions the assistant made of a document: what each one changed, and
// a way back to it.
class CheckpointsDialog : public QDialog
{
    Q_OBJECT
public:
    // A null checkpoint selects the newest.
    CheckpointsDialog(ai::Workspace *workspace, const QUuid &checkpointId, QWidget *parent = nullptr);

    QUuid selectedId() const { return m_selected; } // null for the original
    void select(const QUuid &id);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void refresh();
    void showDetail();

    QPointer<ai::Workspace> m_workspace;
    QUuid m_selected;
    QList<QUuid> m_listed;
    QWidget *m_browser;
    QVBoxLayout *m_rows;
    Text *m_empty;
    Text *m_title;
    Text *m_detail;
    ChangeCounts *m_counts;
    DiffView *m_diff;
    QWidget *m_footer;
    QWidget *m_actions;
    QWidget *m_confirmation;
    ActionButton *m_restore;
    ActionButton *m_restoreOriginal;
};

} // namespace Studio
