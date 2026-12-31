#pragma once

#include <QFrame>
#include <QStringList>

class QLabel;
class QListWidget;
class SearchField;
class WorkspaceIndex;

// Finds a document of the workspace by typing part of its name. It lies over
// the window and goes away as soon as the focus is elsewhere in it.
class QuickOpen : public QFrame
{
    Q_OBJECT
public:
    QuickOpen(WorkspaceIndex *index, const QStringList &recents, QWidget *parent);

    void open(const QString &query = {});
    void dismiss();

signals:
    void chosen(const QString &path);
    void dismissed();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void search();
    void place();
    void choose(int row);

    WorkspaceIndex *m_index;
    QStringList m_recents;
    SearchField *m_field;
    QListWidget *m_list;
    QLabel *m_message;
    QLabel *m_note;
};
