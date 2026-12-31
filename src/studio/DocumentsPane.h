#pragma once

#include "studio/StudioPaneComponents.h"

#include <QList>
#include <QString>
#include <QStringList>

class QVBoxLayout;
class SearchField;

// One open document, passed in from MainWindow.
struct OpenDocumentInfo
{
    QString title;
    QString folder; // parent folder name; empty when the document is unsaved
    bool active = false;
    bool edited = false;
    int tabIndex = -1;
};

// The Documents pane: the open documents, then the recently opened ones.
// A filter field narrows both. Rows are tall, quiet and icon-led, with the
// folder as metadata (macOS StudioDocumentsPane).
class DocumentsPane : public StudioPane
{
    Q_OBJECT
public:
    explicit DocumentsPane(QWidget *parent = nullptr);

    void setOpenDocuments(const QList<OpenDocumentInfo> &documents);
    // Recent paths, already excluding the open documents (MainWindow filters).
    void setRecents(const QStringList &paths);
    void refreshTheme() override;

signals:
    void tabActivated(int tabIndex);
    void tabCloseRequested(int tabIndex);
    void recentActivated(const QString &path);
    void recentRemoveRequested(const QString &path);

private:
    void rebuild();
    static bool matchesFilter(const QString &name, const QString &filter);

    SearchField *m_filter;
    QWidget *m_rowsHolder; // rebuilt on every change; sits below the filter
    QVBoxLayout *m_stack;
    QList<OpenDocumentInfo> m_documents;
    QStringList m_recents;
};
